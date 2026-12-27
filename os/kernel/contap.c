// コンソールの写し（タップ）: サービス（services/telnetd.c など）がコンソールにつながるための仕組み。
// コンソールに出した文字（uart_write。UART・USB と同じもの）を 64KB のバッファに写し、サービスが
// service_poll の中で読み出す（contap_read）。サービスからの入力はシェルの受信バッファに入れる（uart_rx_push）。
// カーネルからサービスの関数を呼ぶことはしない（出力はどのコア・割り込みを止めた場所からも来るため）。
//
// バッファがいっぱいなら、サービスが読むのを待つ（サービスはコア 3 で動くので、別のコアからは待てる）。
// 待つ間は USB の割り込みの処理を自分で呼ぶ（TCP の確認応答が届かないとサービスが送れないため）。
// 0.5 秒進まなければ、読まれるまで捨てる（相手が受け取らないとき）。サービスのコア自身の出力は待たない。
// 端末のモードとマウスのボタンの覚えは termtrack.c

#include <stdatomic.h>
#include <string.h>
#include "contap.h"
#include "svc.h"
#include "app.h"
#include "timer.h"
#include "uart.h"
#include "usb.h"
#include "../libc/signal_os.h"
#include "cpu.h"
#include "spin.h"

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

// 入るだけ入れて、入れた数を返す
static size_t push(const char *s, size_t n)
{
    uint64_t daif = spin_lock_irq(&lock);
    size_t room = (tail + TAP_SIZE - head - 1) % TAP_SIZE, first = TAP_SIZE - head;
    if (n > room)
        n = room;
    if (n == 1) {               // printf など（1 文字ずつ来る）の近道
        buf[head] = (uint8_t)*s;
        head = first == 1 ? 0 : head + 1;
        spin_unlock_irq(&lock, daif);
        return 1;
    }
    if (first > n)
        first = n;
    memcpy(buf + head, s, first);
    memcpy(buf, s + first, n - first);
    head = (head + (uint32_t)n) % TAP_SIZE;
    spin_unlock_irq(&lock, daif);
    return n;
}

// コンソールの出力（uart_write から）。開いていて、読まれていれば true
static bool tap_write(const char *s, size_t n)
{
    uint64_t deadline = 0;
    while (atomic_load(&active)) {
        size_t k = push(s, n);
        s += k;
        n -= k;
        if (n == 0)
            return !stalled;
        if (stalled || cpu_id() == SVC_CORE)
            return false;
        cpu_wake_others();     // サービスのコアを起こす
        usb_handle_irq();
        uint64_t now = timer_now_us();
        if (!deadline || k > 0)
            deadline = now + 500000;
        else if (now > deadline)
            stalled = true;
    }
    return false;
}

static void restore_size(void);

static void open_tap(void)
{
    if (!registered) {
        uart_add_tx_mirror(tap_write, nullptr);
        registered = true;
    }
    uint64_t daif = spin_lock_irq(&lock);
    head = tail = 0;
    stalled = false;
    spin_unlock_irq(&lock, daif);
    // 新しい端末は何も映していない（前の接続が閉じた後も、アプリ（fd・mi など）は動き続けている）:
    // アプリが使っていた端末のモードを送り直し、前の接続で押したまま切れたマウスのボタンを離し、
    // アプリに描き直させる（ncurses のアプリは、新しい端末の大きさをサービスが知らせたときに contap_set_size が
    // 描き直させる）
    char modes[256];
    size_t n = term_modes_replay(modes, sizeof modes);
    push(modes, n);
    term_mouse_release();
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
    uint64_t daif = spin_lock_irq(&lock);
    int k = (int)((head + TAP_SIZE - tail) % TAP_SIZE), first = TAP_SIZE - (int)tail;
    if (k > n)
        k = n;
    if (first > k)
        first = k;
    memcpy(p, buf + tail, (size_t)first);
    memcpy(p + first, buf, (size_t)(k - first));
    tail = (tail + (uint32_t)k) % TAP_SIZE;
    if (k)
        stalled = false;
    spin_unlock_irq(&lock, daif);
    return k;
}

void contap_input(const void *p, int n)
{
    if (n > 0) {
        atomic_store(&last_input_us, timer_now_us());
        term_mouse_track(p, n);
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
    term_mouse_track(p, k);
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
