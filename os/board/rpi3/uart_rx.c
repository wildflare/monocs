// PL011 UART の受信: 受信バッファと、受け取ったときに効かせるキー（Ctrl-C・Ctrl-\\・Ctrl-S・Ctrl-Q）。USB・telnet・ssh から
// 届いた文字もここに入る（uart_rx_push）。出典は uart.c の頭

#include <stdatomic.h>
#include "uart.h"
#include "bcm2837.h"
#include "mmio.h"
#include "sysreg.h"
#include "timer.h"
#include "../../kernel/term.h"
#include "../../kernel/spin.h"
#include "../../libc/signal_os.h"
#include "../../libc/termios_os.h"

// UART0_FR・DR のビット（13.4 節）
#define FR_RXFE         (1U << 4)   // 受信 FIFO が空
#define DR_ERRORS       (0xFU << 8) // DR の OE・BE・PE・FE

// 受信バッファ。書くのは割り込み（uart_poll_rx）、読むのは uart_getc・uart_read。どのコアからも読むので、
// rx_lock（割り込みを止めて取るスピンロック）で守る。MMU を有効にする前は使わない（タイマーの後から）
#define RX_BUF_SIZE     (64 * 1024)
#define CTRL_C          0x03
#define CTRL_BACKSLASH  0x1C    // raw のときの中断（Linux の SIGQUIT と同じキー）
#define CTRL_S          0x13    // 出力を止める（XOFF。termios の IXON）
#define CTRL_Q          0x11    // 出力を再開する（XON）

static char rx_buf[RX_BUF_SIZE];
static uint32_t rx_head, rx_tail;
static uint64_t rx_dropped;
static atomic_flag rx_lock = ATOMIC_FLAG_INIT;

static bool (*ctrl_c_handler)(void);
static volatile bool raw_keys;
static const char *interrupt_name = "^C";   // 最後にアプリを止めたキー（表示用）

bool uart_get_raw(void)
{
    return raw_keys;
}

void uart_set_raw(bool raw)
{
    raw_keys = raw;
}

const char *uart_interrupt_key_name(void)
{
    return interrupt_name;
}

static volatile bool interrupt_quit;     // 最後のキーが Ctrl-\（SIGQUIT にあたる。いつも止める）

// Ctrl-S・Ctrl-Q（2026-11-19。Linux の端末の IXON と同じ）: 流れている出力を止める・再開する。キーはアプリに渡さない。
// raw のとき（curses のアプリ。mi の Ctrl-S は保存）と、アプリが IXON を外したときは、ふつうのキー。
// 止めるのは、アプリとシェルの画面への出力だけ（os/libc/console.c の screen_write が待つ）。Ctrl-C などの中断のキーでも
// 再開する（Linux と同じ）
static volatile bool out_paused;

bool uart_output_paused(void)
{
    return out_paused;
}

void uart_output_resume(void)
{
    out_paused = false;
}

// 流れの止め・再開のキーなら扱って true（受信バッファに入れない）
static bool flow_key(char c)
{
    if (raw_keys || (c != CTRL_S && c != CTRL_Q) || !term_ixon())
        return false;
    out_paused = c == CTRL_S;
    return true;
}

// アプリを止めるキーか（普段は Ctrl-C と Ctrl-\、raw のときは Ctrl-\ だけ。raw の Ctrl-C は文字としてアプリに渡す）。
// Ctrl-C は、アプリが SIGINT に関数を登録していれば、止めずにそれを呼ぶ（os/kernel/app.c、os/libc/signal.c）。
// Ctrl-\ はいつも止める（Linux の SIGQUIT の既定と同じ。SIGINT を受けて計算し続けるアプリも止められるように）
static bool is_interrupt_key(char c)
{
    if (c != CTRL_BACKSLASH && (raw_keys || c != CTRL_C))
        return false;
    interrupt_quit = c == CTRL_BACKSLASH;
    interrupt_name = interrupt_quit ? "^\\" : "^C";
    return true;
}

// アプリが動いていないときに押された Ctrl-C・Ctrl-\\ の数（シェルの for・while を止める。bin/sh/sh.c）
static atomic_uint shell_interrupts;

// 止めるキーがアプリに効いたら、まだ読まれていない入力を捨てる（Linux の端末の ISIG と同じ。NOFLSH はない）。
// 大きな貼り付けの途中でアプリを止めたとき、残りがシェルのコマンドとして流れ込まないように。rx_lock の中で
static volatile uint32_t rx_flushes;
static volatile int part_state;         // 大きさの答え（下の size_match）。0 なし、1〜4 は "ESC [ 8 ;" のうち届いた数、5 は行、6 は桁の前、7 は桁の途中
static void rx_flush_locked(void)
{
    rx_tail = rx_head;
    part_state = 0;
    rx_flushes++;
}

uint32_t uart_shell_interrupts(void)
{
    return shell_interrupts;
}

void uart_count_shell_interrupt(void)
{
    shell_interrupts++;
}

bool uart_interrupt_is_quit(void)
{
    return interrupt_quit;
}

// Ctrl-\ を受けたのと同じにする（文字は入れない。SIGINT の関数があっても止める。ssh の exec の相手が
// いなくなったとき。os/kernel/rexec.c）
void uart_raise_interrupt(void)
{
    interrupt_quit = true;
    interrupt_name = "^\\";
    if (ctrl_c_handler && ctrl_c_handler())
        return;
    shell_interrupts++;
}

void uart_set_ctrl_c_handler(bool (*handler)(void))
{
    ctrl_c_handler = handler;
}

// 端末から届いた 1 文字が、止める・再開するキーなら効かせる（ssh -t の行の入力も。os/kernel/rexec.c）
int uart_control_key(char c)
{
    if (flow_key(c))
        return UART_KEY_TAKEN;
    if (!is_interrupt_key(c))
        return UART_KEY_PLAIN;
    out_paused = false;
    if (ctrl_c_handler && ctrl_c_handler())
        return UART_KEY_STOPPED;
    shell_interrupts++;
    return UART_KEY_PLAIN;
}

// 端末の大きさの答え（ESC [ 8 ; 行 ; 桁 t。os/kernel/term.c の term_poll が聞く）を入力から抜く。打たれたキーと混ざって
// 届くので、受信バッファに入れながら形を見て、そろったらその分を取り消す。途中の分は、読む側に見せない（rx_end）。
// 続きが 50ms 来なければ、ふつうの入力（ESC のキーなど）
#define SIZE_PART_US    50000
static volatile uint64_t size_until;    // この時刻まで見る（0: 見ない）
static uint64_t part_until;
static uint32_t part_start;             // 途中の分の始まり（rx_buf の位置）
static int size_rows, size_cols;

void uart_expect_size(uint64_t until)
{
    size_until = until;
}

// c は rx_buf の at に入れた
static void size_match(char c, uint32_t at)
{
    static const char head[] = "\x1b[8;";
    if (part_state && timer_now_us() > part_until)
        part_state = 0;
    if (c == '\x1b') {
        part_start = at;
        part_until = timer_now_us() + SIZE_PART_US;
        part_state = part_until < size_until + SIZE_PART_US ? 1 : 0;
        return;
    }
    if (part_state == 0)
        return;
    if (part_state < 4) {
        part_state = c == head[part_state] ? part_state + 1 : 0;
        size_rows = size_cols = 0;
    } else if (c >= '0' && c <= '9') {
        int *v = part_state <= 5 ? &size_rows : &size_cols;
        *v = *v * 10 + (c - '0');
        part_state = *v > 9999 ? 0 : part_state <= 5 ? 5 : 7;
    } else if (c == ';' && part_state == 5) {
        part_state = 6;
    } else {
        if (c == 't' && part_state == 7) {
            rx_head = part_start;
            term_size_answer(size_rows, size_cols);
        }
        part_state = 0;
    }
}

// 読む側に見せる終わり（rx_lock の中で）
static uint32_t rx_end(void)
{
    if (part_state && timer_now_us() > part_until)
        part_state = 0;
    return part_state ? part_start : rx_head;
}

// 届いた 1 文字を受信バッファに入れる（rx_lock の中で）。止める・再開するキーは、ここで効かせて入れない。
// いっぱいで入らなければ false（アプリに効いた中断のキーは、いっぱいでも受け取る: たまった分を捨てるので空く）
static bool rx_put_locked(char c)
{
    switch (uart_control_key(c)) {
    case UART_KEY_TAKEN:
        return true;
    case UART_KEY_STOPPED:
        rx_flush_locked();      // アプリに効いたときだけ（シェルの recv のデータは捨てない）
        return true;
    default:
        break;
    }
    uint32_t next = (rx_head + 1) % RX_BUF_SIZE;
    if (next == rx_tail)
        return false;
    uint32_t at = rx_head;
    rx_buf[at] = c;
    rx_head = next;
    if (size_until)
        size_match(c, at);
    return true;
}

// FIFO を受信バッファに移す（rx_lock の中で）
static void rx_drain(void)
{
    while (!(mmio_read32(UART0_FR) & FR_RXFE)) {
        uint32_t dr = mmio_read32(UART0_DR);
        if (dr & DR_ERRORS)
            continue;       // フレーミング・パリティ・ブレーク・オーバーラン（線を外したときの雑音など）は捨てる
        if (!rx_put_locked((char)(dr & 0xFF)))
            rx_dropped++;   // あふれた分は捨てる
    }
}

// あふれた分は捨てる
void uart_rx_push(const char *p, size_t n)
{
    uint64_t daif = spin_lock_irq(&rx_lock);
    for (size_t i = 0; i < n; i++)
        if (!rx_put_locked(p[i]))
            rx_dropped++;
    spin_unlock_irq(&rx_lock, daif);
}

// uart_rx_push と同じだが、受信バッファに入りきらない分は捨てずに残す。受け取ったバイト数を返す
// （残りは呼んだ側が持ち、空いてから渡し直す。telnet・ssh のサービスが、送り手を待たせるのに使う）
size_t uart_rx_push_some(const char *p, size_t n)
{
    uint64_t daif = spin_lock_irq(&rx_lock);
    size_t i = 0;
    while (i < n && rx_put_locked(p[i]))
        i++;
    spin_unlock_irq(&rx_lock, daif);
    return i;
}

// 止めるキーで入力を捨てた回数（増えたら、サービスが預かっている入力も捨てる）
uint32_t uart_rx_flushes(void)
{
    return rx_flushes;
}

void uart_rx_unread(const char *p, size_t n)
{
    // 受信バッファの先頭（次に読まれる位置の前）に、後ろから戻す
    uint64_t daif = spin_lock_irq(&rx_lock);
    for (size_t i = n; i-- > 0;) {
        uint32_t prev = (rx_tail + RX_BUF_SIZE - 1) % RX_BUF_SIZE;
        if (prev == rx_head)
            break;  // いっぱい
        rx_tail = prev;
        rx_buf[rx_tail] = p[i];
    }
    spin_unlock_irq(&rx_lock, daif);
}

void uart_poll_rx(void)
{
    uint64_t daif = spin_lock_irq(&rx_lock);
    rx_drain();
    spin_unlock_irq(&rx_lock, daif);
}

bool uart_has_input(void)
{
    if (!part_state)
        return rx_head != rx_tail || !(mmio_read32(UART0_FR) & FR_RXFE);
    uint64_t daif = spin_lock_irq(&rx_lock);    // 大きさの答えの途中かもしれないものがある
    rx_drain();
    bool have = rx_end() != rx_tail;
    spin_unlock_irq(&rx_lock, daif);
    return have;
}

void uart_wait_input(void)
{
    // 割り込みを止めて調べてから眠る（調べた後に届いた文字の割り込みでも起きる）
    uint64_t daif = read_sysreg(daif);
    irq_disable();
    if (!uart_has_input())
        cpu_idle();
    write_sysreg(daif, daif);
    signal_point();     // 割り込みが入る状態に戻ったところで、届いたシグナルを渡す（os/libc/signal.c）
}

char uart_getc(void)
{
    for (;;) {
        uint64_t daif = spin_lock_irq(&rx_lock);
        rx_drain();
        if (rx_end() != rx_tail) {
            char c = rx_buf[rx_tail];
            rx_tail = (rx_tail + 1) % RX_BUF_SIZE;
            spin_unlock_irq(&rx_lock, daif);
            return c;
        }
        spin_unlock_irq(&rx_lock, daif);
        uart_wait_input();
    }
}

size_t uart_read(void *buf, size_t n, uint64_t timeout_us)
{
    char *p = buf;
    size_t got = 0;
    uint64_t end = timer_now_us() + timeout_us;
    while (got < n) {
        size_t before = got;
        uint64_t daif = spin_lock_irq(&rx_lock);
        rx_drain();
        uint32_t stop = rx_end();
        while (got < n && stop != rx_tail) {
            p[got++] = rx_buf[rx_tail];
            rx_tail = (rx_tail + 1) % RX_BUF_SIZE;
        }
        spin_unlock_irq(&rx_lock, daif);
        if (got > before)
            end = timer_now_us() + timeout_us;  // 届いている間は待ち続ける
        else if (timer_now_us() > end)
            break;
        else
            uart_wait_input();
    }
    return got;
}

uint64_t uart_rx_dropped(void)
{
    return rx_dropped;
}
