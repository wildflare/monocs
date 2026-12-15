// コンソールの写し（タップ）: サービス（services/telnetd.c など）がコンソールにつながるための仕組み。
// コンソールに出した文字（uart_putc。UART・USB と同じもの）を 64KB のバッファに写し、サービスが
// service_poll の中で読み出す（contap_read）。サービスからの入力はシェルの受信バッファに入れる（uart_rx_push）。
// カーネルからサービスの関数を呼ぶことはしない（出力はどのコア・割り込みを止めた場所からも来るため）。
//
// バッファがいっぱいなら、サービスが読むのを待つ（サービスはコア 3 で動くので、別のコアからは待てる）。
// 待つ間は USB の割り込みの処理を自分で呼ぶ（TCP の確認応答が届かないとサービスが送れないため）。
// 0.5 秒進まなければ、読まれるまで捨てる（相手が受け取らないとき）。サービスのコア自身の出力は待たない。

#include <stdatomic.h>
#include <stdio.h>
#include "contap.h"
#include "svc.h"
#include "app.h"
#include "sysreg.h"
#include "../drivers/timer.h"
#include "../drivers/uart.h"
#include "../drivers/usb.h"
#include "../libc/signal_os.h"

#define TAP_SIZE (64 * 1024)
static uint8_t buf[TAP_SIZE];
static uint32_t head, tail;
static atomic_flag lock = ATOMIC_FLAG_INIT;
static atomic_bool active;
static bool stalled;
static atomic_int win_rows, win_cols;
static bool registered;
static atomic_bool hangup;              // シェルの exit から、サービスへ
static _Atomic uint64_t last_input_us;  // 写しから最後に入力があった時刻（exit がどこで打たれたかの目安）
static _Atomic uint64_t opened_us;      // 開いた・引き継いだ時刻
static atomic_uint generation;          // 開くたび・引き継ぐたびに増える
static atomic_bool fresh_open;          // 開いてから、まだ端末の大きさを知らされていない
static atomic_int real_rows, real_cols; // 少なく見せている間の本当の大きさ（0 なら見せていない）
static _Atomic uint64_t real_at_us;     // 本当の大きさに戻す時刻
#define FAKE_SIZE_US 300000             // 1 行少なく見せる長さ
#define HANGUP_INPUT_US 2000000         // exit の Enter は、この時間の内に写しから来ているはず

static uint64_t lock_take(void)
{
    uint64_t daif = read_sysreg(daif);
    irq_disable();
    while (atomic_flag_test_and_set_explicit(&lock, memory_order_acquire))
        __asm__ volatile("yield");
    return daif;
}

static void lock_give(uint64_t daif)
{
    atomic_flag_clear_explicit(&lock, memory_order_release);
    write_sysreg(daif, daif);
}

static bool push(uint8_t c)
{
    uint64_t daif = lock_take();
    uint32_t next = (head + 1) % TAP_SIZE;
    bool ok = next != tail;
    if (ok) {
        buf[head] = c;
        head = next;
    }
    lock_give(daif);
    return ok;
}

// コンソールの出力（uart_putc から）。開いていて、読まれていれば true
static bool tap_putc(char c)
{
    if (!atomic_load(&active))
        return false;
    uint64_t deadline = 0;
    while (!push((uint8_t)c)) {
        if (stalled || cpu_id() == SVC_CORE || !atomic_load(&active))
            return false;
        __asm__ volatile("dsb sy\n\tsev" ::: "memory");     // サービスのコアを起こす
        usb_handle_irq();
        uint64_t now = timer_now_us();
        if (!deadline)
            deadline = now + 500000;
        else if (now > deadline)
            stalled = true;
    }
    return !stalled;
}

// ---- 端末のモードの覚え ----
// アプリが端末に送ったモード（代わりの画面、マウス、括弧付き貼り付け、キーパッド、modifyOtherKeys、カーソルの表示）を
// コンソールの出力から読み取って覚え、写しを開く・引き継ぐときに新しい端末へ送り直す（tmux・screen と同じ考え）。
// 送り直さないと、引き継いだ端末はマウス・貼り付け・Alt 付きのキーなどを送ってこない（mi が直接 printf するものも）。
// uart_putc が送信のロックの中で 1 文字ずつ呼ぶ（contap_track）
static const uint16_t track_modes[] = {1049, 1047, 47, 1, 25, 1000, 1002, 1003, 1004, 1005, 1006, 1015, 2004};
#define NTRACK (sizeof track_modes / sizeof track_modes[0])
static uint8_t mode_state[NTRACK];      // 0 知らない、1 h（入れた）、2 l（切った）
static uint8_t keypad_app;              // 1 ESC =、2 ESC >
static int8_t mok_level = -1;           // modifyOtherKeys（CSI > 4 ; n m）。-1 知らない
static uint8_t tr_state;                // 0 ふつう、1 ESC の後、2 CSI の中
static char tr_par[24];
static uint8_t tr_len;

static void track_csi(char final)
{
    if (tr_len > 0 && tr_par[0] == '?' && (final == 'h' || final == 'l')) {
        int v = 0;
        bool have = false;
        for (int i = 1; i <= tr_len; i++) {
            char c = i < tr_len ? tr_par[i] : ';';
            if (c >= '0' && c <= '9') {
                v = v * 10 + (c - '0');
                have = true;
            } else if (c == ';') {
                for (unsigned k = 0; have && k < NTRACK; k++)
                    if (track_modes[k] == v)
                        mode_state[k] = final == 'h' ? 1 : 2;
                v = 0;
                have = false;
            } else {
                return;
            }
        }
    } else if (final == 'm' && tr_len >= 3 && tr_par[0] == '>' && tr_par[1] == '4') {
        int v = 0;
        if (tr_len == 2 || tr_par[2] != ';')
            return;
        for (int i = 3; i < tr_len; i++) {
            if (tr_par[i] < '0' || tr_par[i] > '9')
                return;
            v = v * 10 + (tr_par[i] - '0');
        }
        mok_level = (int8_t)(v > 9 ? 9 : v);
    }
}

void contap_track(char c)
{
    switch (tr_state) {
    case 0:
        if (c == 0x1b)
            tr_state = 1;
        return;
    case 1:
        tr_state = 0;
        if (c == '[') {
            tr_state = 2;
            tr_len = 0;
        } else if (c == '=') {
            keypad_app = 1;
        } else if (c == '>') {
            keypad_app = 2;
        } else if (c == 0x1b) {
            tr_state = 1;
        }
        return;
    default:
        if (c >= 0x40 && c <= 0x7e) {
            track_csi(c);
            tr_state = 0;
        } else if (c == 0x1b) {
            tr_state = 1;
        } else if (tr_len < sizeof tr_par) {
            tr_par[tr_len++] = c;
        } else {
            tr_state = 0;       // 長すぎる: 覚えているものとは関係ない
        }
        return;
    }
}

static void push_str(const char *s)
{
    while (*s)
        push((uint8_t)*s++);
}

static void push_num(unsigned v)
{
    char b[8];
    int n = 0;
    do
        b[n++] = (char)('0' + v % 10);
    while ((v /= 10) && n < 8);
    while (n)
        push((uint8_t)b[--n]);
}

// 覚えているモードを写しの頭に入れる（新しい端末に送る）。代わりの画面を先に
static void replay_modes(void)
{
    for (unsigned k = 0; k < NTRACK; k++) {
        bool show_cursor = track_modes[k] == 25;
        if (mode_state[k] == 1 || (show_cursor && mode_state[k] == 2)) {
            push_str("\x1b[?");
            push_num(track_modes[k]);
            push(mode_state[k] == 1 ? 'h' : 'l');
        }
    }
    if (keypad_app == 1)
        push_str("\x1b=");
    if (mok_level > 0) {
        push_str("\x1b[>4;");
        push_num((unsigned)mok_level);
        push('m');
    }
}

// ---- アプリの終わりに端末のモードを戻す（2026-12-15。前は Monocs の小さな curses（os/curses）が、自分が入れたものを
// 戻していた。curses を本物の ncurses に 1 本化したので、上で覚えたモードで戻す。docs/simplify.md の B1）
static_assert(NTRACK <= sizeof ((TermModes *)0)->m, "TermModes が小さい");
static const TermModes *term_base;      // いま動いているいちばん内側のアプリが始まったときのモード

void term_modes_save(TermModes *t)
{
    for (unsigned k = 0; k < NTRACK; k++)
        t->m[k] = mode_state[k];
    t->keypad = keypad_app;
    t->mok = mok_level;
}

static void add_str(char *b, size_t *n, size_t size, const char *s)
{
    while (*s && *n + 1 < size)
        b[(*n)++] = *s++;
    b[*n] = '\0';
}

static void add_mode(char *b, size_t *n, size_t size, unsigned mode, bool on)
{
    char t[16];
    snprintf(t, sizeof t, "\x1b[?%u%c", mode, on ? 'h' : 'l');
    add_str(b, n, size, t);
}

// 知らない（0）は端末の既定（カーソルの表示 25 だけが入っている）
static bool mode_on(unsigned k, uint8_t st)
{
    return st ? st == 1 : track_modes[k] == 25;
}

// t のときと違うモードを、t のときに戻す（送ったものは contap_track が覚え直す）。代わりの画面は最後に出る
// （戻した後の表示が元の画面に残るように）。例外の処理の中からも呼ぶ（uart_puts だけを使う）
void term_modes_restore(const TermModes *t)
{
    char b[256];
    size_t n = 0;
    b[0] = '\0';
    for (unsigned pass = 0; pass < 2; pass++)
        for (unsigned k = 0; k < NTRACK; k++) {
            bool is_alt = track_modes[k] == 1049 || track_modes[k] == 1047 || track_modes[k] == 47;
            if (is_alt != (pass == 1))
                continue;
            bool want = mode_on(k, t->m[k]);
            if (mode_on(k, mode_state[k]) != want) {
                if (pass == 0 && !n)
                    add_str(b, &n, sizeof b, "\x1b[0m");
                add_mode(b, &n, sizeof b, track_modes[k], want);
            }
        }
    if ((keypad_app == 1) != (t->keypad == 1))
        add_str(b, &n, sizeof b, t->keypad == 1 ? "\x1b=" : "\x1b>");
    if ((mok_level > 0 ? mok_level : 0) != (t->mok > 0 ? t->mok : 0)) {
        char m[16];
        snprintf(m, sizeof m, "\x1b[>4;%dm", t->mok > 0 ? t->mok : 0);
        add_str(b, &n, sizeof b, m);
    }
    if (n)
        uart_puts(b);
}

const TermModes *term_modes_base(const TermModes *base)
{
    const TermModes *old = term_base;
    term_base = base;
    return old;
}

void term_modes_restore_base(void)
{
    if (term_base)
        term_modes_restore(term_base);
}

static void release_mouse(void);
static void restore_size(void);

static void open_tap(void)
{
    if (!registered) {
        uart_add_tx_mirror(tap_putc, nullptr);
        registered = true;
    }
    uint64_t daif = lock_take();
    head = tail = 0;
    stalled = false;
    lock_give(daif);
    // 新しい端末は何も映していない（前の接続が閉じた後も、アプリ（fd・mi など）は動き続けている）:
    // アプリが使っていた端末のモードを送り直し、前の接続で押したまま切れたマウスのボタンを離し、
    // アプリに描き直させる（ncurses のアプリは、新しい端末の大きさをサービスが知らせたときに contap_set_size が
    // 描き直させる）
    replay_modes();
    release_mouse();
    atomic_store(&fresh_open, true);
    atomic_store(&hangup, false);
    atomic_store(&last_input_us, 0);
    atomic_store(&opened_us, timer_now_us());
    atomic_fetch_add(&generation, 1);
    atomic_store(&active, true);
}

int contap_open(void)
{
    if (atomic_load(&active))
        return -1;
    open_tap();
    return 0;
}

unsigned contap_takeover(void)
{
    open_tap();
    return atomic_load(&generation);
}

unsigned contap_generation(void)
{
    return atomic_load(&generation);
}

void contap_release(unsigned gen)
{
    if (atomic_load(&generation) == gen)
        contap_close();
}

int contap_idle_ms(void)
{
    if (!atomic_load(&active))
        return -1;
    uint64_t last = atomic_load(&last_input_us), opened = atomic_load(&opened_us);
    if (last < opened)
        last = opened;
    uint64_t d = (timer_now_us() - last) / 1000;
    return d > 0x7fffffff ? 0x7fffffff : (int)d;
}

// 写しが開いているか（telnet・ssh でだれかがつないでいる。httpd の /.status。os/api の monocs_console_remote）
bool contap_active(void)
{
    return atomic_load(&active);
}

void contap_close(void)
{
    atomic_store(&real_rows, 0);
    atomic_store(&active, false);
    atomic_store(&win_rows, 0);
    atomic_store(&win_cols, 0);
}

int contap_read(void *out, int n)
{
    restore_size();
    uint8_t *p = out;
    uint64_t daif = lock_take();
    int k = 0;
    while (k < n && tail != head) {
        p[k++] = buf[tail];
        tail = (tail + 1) % TAP_SIZE;
    }
    if (k)
        stalled = false;
    lock_give(daif);
    return k;
}

// ---- 入力のマウスのボタンの覚え ----
// 写しから届いたマウスの知らせ（SGR: ESC [ < b ; x ; y M（押した）・m（離した）、X10: ESC [ M b x y）を読み、
// ボタンが押されたままかを覚える。押したまま接続が切れて引き継がれると、アプリ（ncurses）は押されたままだと
// 思い込むので、引き継いだときに「離した」を補う（contap_takeover）。写しの入力はサービスのコア 3 だけが呼ぶ
static uint8_t in_state;                // 0 ふつう、1 ESC、2 ESC [、3 SGR の数、4〜6 X10 の 3 バイト
static char in_par[16];
static uint8_t in_len, x10[3];
static int mouse_down = -1;             // 押されているボタン（0〜2）。-1 は押されていない
static int mouse_x = 1, mouse_y = 1;
static bool mouse_sgr = true;

static void sgr_mouse(char final)
{
    int v[3] = {0, 0, 0}, i = 0;
    for (int k = 0; k < in_len; k++) {
        char c = in_par[k];
        if (c >= '0' && c <= '9')
            v[i] = v[i] * 10 + (c - '0');
        else if (c == ';' && i < 2)
            i++;
        else
            return;
    }
    if (i != 2)
        return;
    int b = v[0];
    mouse_sgr = true;
    mouse_x = v[1];
    mouse_y = v[2];
    if (b & 64)
        return;                         // ホイール（押したままにはならない）
    if (final == 'm')
        mouse_down = -1;
    else if (!(b & 32))                 // 動かしただけ（32）は数えない
        mouse_down = b & 3;
}

static void track_input(const uint8_t *p, int n)
{
    for (int k = 0; k < n; k++) {
        uint8_t c = p[k];
        switch (in_state) {
        case 0:
            if (c == 0x1b)
                in_state = 1;
            break;
        case 1:
            in_state = c == '[' ? 2 : c == 0x1b ? 1 : 0;
            break;
        case 2:
            if (c == '<') {
                in_state = 3;
                in_len = 0;
            } else if (c == 'M') {
                in_state = 4;
            } else {
                in_state = c == 0x1b ? 1 : 0;
            }
            break;
        case 3:
            if (c == 'M' || c == 'm') {
                sgr_mouse((char)c);
                in_state = 0;
            } else if (in_len < sizeof in_par && ((c >= '0' && c <= '9') || c == ';')) {
                in_par[in_len++] = (char)c;
            } else {
                in_state = c == 0x1b ? 1 : 0;
            }
            break;
        default:                        // X10: 3 バイト（32 を足した値）
            x10[in_state - 4] = c;
            if (++in_state == 7) {
                int b = x10[0] - 32;
                mouse_sgr = false;
                mouse_x = x10[1] - 32;
                mouse_y = x10[2] - 32;
                if (!(b & 64) && !(b & 32))
                    mouse_down = (b & 3) == 3 ? -1 : b & 3;
                in_state = 0;
            }
            break;
        }
    }
}

// 引き継ぐとき: 押されたままなら「離した」をアプリに渡す。読みかけのシーケンスは捨てる
static void release_mouse(void)
{
    in_state = 0;
    if (mouse_down < 0)
        return;
    char b[32];
    int n = 0;
    if (mouse_sgr) {
        n = snprintf(b, sizeof b, "\x1b[<%d;%d;%dm", mouse_down, mouse_x, mouse_y);
    } else {
        b[0] = 0x1b, b[1] = '[', b[2] = 'M', b[3] = 32 + 3;
        b[4] = (char)(32 + (mouse_x < 223 ? mouse_x : 223));
        b[5] = (char)(32 + (mouse_y < 223 ? mouse_y : 223));
        n = 6;
    }
    mouse_down = -1;
    uart_rx_push(b, (size_t)n);
}

void contap_input(const void *p, int n)
{
    if (n > 0) {
        atomic_store(&last_input_us, timer_now_us());
        track_input(p, n);
        uart_rx_push(p, (size_t)n);
    }
}

// contap_input と同じだが、シェルの受信バッファに入りきらない分は捨てない。受け取ったバイト数を返す
int contap_input_some(const void *p, int n)
{
    if (n <= 0)
        return 0;
    atomic_store(&last_input_us, timer_now_us());
    int k = (int)uart_rx_push_some(p, (size_t)n);
    track_input(p, k);
    return k;
}

// 止めるキー（Ctrl-C・Ctrl-\\）で、読まれていない入力を捨てた回数。サービスは、増えたら預かっている入力も捨てる
unsigned contap_input_flushes(void)
{
    return uart_rx_flushes();
}

bool contap_request_hangup(void)
{
    uint64_t last = atomic_load(&last_input_us);
    if (!atomic_load(&active) || last == 0 || timer_now_us() - last > HANGUP_INPUT_US)
        return false;
    atomic_store(&hangup, true);
    return true;
}

bool contap_hangup(void)
{
    return atomic_load(&active) && atomic_exchange(&hangup, false);
}

// 新しく開いた写しの最初の大きさの知らせでは、ncurses のアプリ（fd・Telescope など）に画面を全部描き直させる。
// ncurses は SIGWINCH を受けても大きさが前と同じなら描き直さない（新しい端末は何も映していないのに）。
// そこで FAKE_SIZE_US の間だけ、だれに聞かれても 1 行少ない大きさを答え、その後で本当の大きさに戻して
// もう一度 SIGWINCH を送る（ncurses は 2 回とも大きさが変わったとみなし、全部を描き直す。sshftp がファイラーから
// 戻るときと同じ手）。最後の知らせはいつも本当の大きさなので、聞く順番がどうでも最後は本当の大きさで組み直す
// （最初の版は「次に聞かれた 1 回だけ」少なく答え、SIGWINCH を自分で受ける Telescope の画面が崩れた）
void contap_set_size(int rows, int cols)
{
    bool fresh = rows > 1 && cols > 0 && atomic_exchange(&fresh_open, false) && app_user_running();
    atomic_store(&real_rows, fresh ? rows : 0);     // 少なく見せている途中に大きさが変わったら、それに従う
    atomic_store(&real_cols, fresh ? cols : 0);
    if (fresh) {
        atomic_store(&real_at_us, timer_now_us() + FAKE_SIZE_US);
        rows--;
    }
    int old_r = atomic_exchange(&win_rows, rows), old_c = atomic_exchange(&win_cols, cols);
    if (fresh || old_r != rows || old_c != cols)
        signal_post_winch();    // アプリが SIGWINCH に関数を登録していれば渡す（os/libc/signal.c）
}

// 少なく見せる時間が過ぎたら本当の大きさに戻す（サービスが写しを読むたび・大きさを聞かれるたびに調べる）
static void restore_size(void)
{
    int r = atomic_load(&real_rows);
    if (r <= 0 || timer_now_us() < atomic_load(&real_at_us))
        return;
    int c = atomic_load(&real_cols);
    if (!atomic_compare_exchange_strong(&real_rows, &r, 0))
        return;
    atomic_store(&win_rows, r);
    atomic_store(&win_cols, c);
    signal_post_winch();
}

bool contap_size(int *rows, int *cols)
{
    restore_size();
    int r = atomic_load(&win_rows), c = atomic_load(&win_cols);
    if (!atomic_load(&active) || r <= 0 || c <= 0)
        return false;
    *rows = r;
    *cols = c;
    return true;
}
