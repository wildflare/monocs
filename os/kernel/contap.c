// コンソールの写し（タップ）: サービス（services/telnetd.c など）がコンソールにつながるための仕組み。
// コンソールに出した文字（uart_putc。UART・USB と同じもの）を 64KB のバッファに写し、サービスが
// service_poll の中で読み出す（contap_read）。サービスからの入力はシェルの受信バッファに入れる（uart_rx_push）。
// カーネルからサービスの関数を呼ぶことはしない（出力はどのコア・割り込みを止めた場所からも来るため）。
//
// バッファがいっぱいなら、サービスが読むのを待つ（サービスはコア 3 で動くので、別のコアからは待てる）。
// 待つ間は USB の割り込みの処理を自分で呼ぶ（TCP の確認応答が届かないとサービスが送れないため）。
// 0.5 秒進まなければ、読まれるまで捨てる（相手が受け取らないとき）。サービスのコア自身の出力は待たない。

#include <stdatomic.h>
#include "contap.h"
#include "svc.h"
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
static atomic_uint redraw_gen;          // 引き継ぐたびに増える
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
    replay_modes();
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
    // 新しい端末は何も映していない: アプリに描き直させる（SIGWINCH。Monocs の curses は redraw_gen で全部を描き直す）。
    // 新しい端末の大きさは、この後でサービスが知らせる（違えばもう一度 SIGWINCH。大きさのない端末（ssh -T など）でも描き直す）
    atomic_fetch_add(&redraw_gen, 1);
    signal_post_winch();
    return atomic_load(&generation);
}

unsigned contap_generation(void)
{
    return atomic_load(&generation);
}

unsigned contap_redraw_gen(void)
{
    return atomic_load(&redraw_gen);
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
    atomic_store(&active, false);
    atomic_store(&win_rows, 0);
    atomic_store(&win_cols, 0);
}

int contap_read(void *out, int n)
{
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

void contap_input(const void *p, int n)
{
    if (n > 0) {
        atomic_store(&last_input_us, timer_now_us());
        uart_rx_push(p, (size_t)n);
    }
}

// contap_input と同じだが、シェルの受信バッファに入りきらない分は捨てない。受け取ったバイト数を返す
int contap_input_some(const void *p, int n)
{
    if (n <= 0)
        return 0;
    atomic_store(&last_input_us, timer_now_us());
    return (int)uart_rx_push_some(p, (size_t)n);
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

void contap_set_size(int rows, int cols)
{
    int old_r = atomic_exchange(&win_rows, rows), old_c = atomic_exchange(&win_cols, cols);
    if (old_r != rows || old_c != cols)
        signal_post_winch();    // アプリが SIGWINCH に関数を登録していれば渡す（os/libc/signal.c）
}

bool contap_size(int *rows, int *cols)
{
    int r = atomic_load(&win_rows), c = atomic_load(&win_cols);
    if (!atomic_load(&active) || r <= 0 || c <= 0)
        return false;
    *rows = r;
    *cols = c;
    return true;
}
