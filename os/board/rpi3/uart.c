// PL011 UART ドライバ（GPIO14/15、3Mbps、8N1）
// 出典: BCM2835 ARM Peripherals 6 章（GPIO）、7 章（割り込み）、13 章（UART）
//
// 送信: 送信バッファに入れてすぐ戻り、送信の割り込み（コア 0）でハードウェアの FIFO に移す。
// PL011 の送信割り込みは FIFO が一定量以下の間は立ち続けるので、送るものがなくなったら止め（TXIM を外す）、
// 新しい文字が来たら FIFO に直接書いてから割り込みを戻す（Linux の amba-pl011.c と同じ考え方）。
// バッファがいっぱいのとき（割り込みを止めたまま大量に書く例外の表示など）は、その場で FIFO に書いて空ける。
// 線の速さ（3Mbps、毎秒約 300KB）は変わらないので、出力がバッファより多ければ、その分は待つ。
// 受信: 受信割り込み（FIFO が半分たまったとき、受信が途切れたとき）で FIFO を 64KB の受信バッファに移す
// （uart_rx.c の uart_poll_rx。3Mbps では 16 文字の FIFO が 53μs であふれるため。タイマー割り込みでも念のため移す）。

#include "../../kernel/klog.h"
#include "../../kernel/contap.h"
#include "uart.h"
#include "cpu.h"
#include "pins.h"
#include "../../kernel/spin.h"

#include <stdatomic.h>

// UART0_FR のビット
#define FR_BUSY         (1U << 3)   // 線の上に送っている途中
#define FR_TXFF         (1U << 5)   // 送信 FIFO が満杯

// UART0_LCRH のビット
#define LCRH_FEN        (1U << 4)   // FIFO 有効
#define LCRH_WLEN_8     (3U << 5)   // 8 ビット

// UART0_IMSC・MIS・ICR のビット（13.4 節）
#define INT_RX          (1U << 4)
#define INT_TX          (1U << 5)
#define INT_RT          (1U << 6)   // 受信の途切れ（FIFO に残っているのに 32 ビット分届かない）

// UART0_IFLS: 送信 FIFO が 1/8（2 文字）以下、受信 FIFO が 1/2（8 文字）以上になったら割り込む
#define IFLS_TX_1_8     (0U << 0)
#define IFLS_RX_1_2     (2U << 3)

// UART0_CR のビット
#define CR_UARTEN       (1U << 0)
#define CR_TXE          (1U << 8)
#define CR_RXE          (1U << 9)

// UART の基準クロック。config.txt の init_uart_clock=48000000 に合わせる。
// QEMU はボーレート設定を無視するので、この値は実機向け。
#define UART_CLOCK_HZ   48000000U
// 起動時のボーレート。上限の 3Mbps（分周比 1、誤差なし）。実機（ジャンパー線、Pi 5 の ttyAMA0）で
// 200KB の表示が化けずに届くことを確かめた（2026-11-06）。ファームウェアのログは 115200bps のまま。
// 動いている途中で変えるシェルの baud コマンドは、2026-12-15 に消した（docs/simplify.md の C5）。変えるならここ
#define UART_BAUD       3000000U

// ボーレートの分周比（1/64 単位、四捨五入）= UART_CLOCK_HZ / (16 * baud)。整数部を IBRD、小数部を FBRD に
// （13.4 節）。例: 115200bps は IBRD = 26、FBRD = 3。上限は 1 倍（UART_CLOCK_HZ / 16 = 3Mbps）
#define UART_DIV64      ((UART_CLOCK_HZ * 4 + UART_BAUD / 2) / UART_BAUD)
_Static_assert(UART_DIV64 >= 64 && UART_DIV64 >> 6 <= 0xFFFF, "UART_BAUD is out of range");

void uart_init(void)
{
    // 設定中は UART を止める
    mmio_write32(UART0_CR, 0);

    // GPIO14（TXD0）はプルなし、GPIO15（RXD0）はプルアップ。線を外して USB だけで使うとき、受信の端子が
    // 浮いて雑音を文字として受け取らないように（送らないときの線の状態は High）
    pin_function(14, PIN_ALT0);
    pin_function(15, PIN_ALT0);
    pin_pull(14, 1, PIN_PULL_OFF);
    pin_pull(15, 1, PIN_PULL_UP);

    // 保留中の割り込みをすべてクリアする
    mmio_write32(UART0_ICR, 0x7FF);

    mmio_write32(UART0_IBRD, UART_DIV64 >> 6);
    mmio_write32(UART0_FBRD, UART_DIV64 & 0x3F);

    mmio_write32(UART0_LCRH, LCRH_FEN | LCRH_WLEN_8);
    mmio_write32(UART0_IMSC, 0);
    mmio_write32(UART0_CR, CR_UARTEN | CR_TXE | CR_RXE);
}

// 送信バッファ。どのコアからも書くので、tx_lock（割り込みを止めて取るスピンロック）で守る
#define TX_BUF_SIZE     (64 * 1024)

static char tx_buf[TX_BUF_SIZE];
static uint32_t tx_head, tx_tail;   // 書く位置・読む位置
static bool tx_irq_on;              // 送信割り込みを使っている（TXIM を立てている）
static bool tx_buffered;            // バッファを使う（割り込みの準備ができてから。uart_enable_irq）
static atomic_flag tx_lock = ATOMIC_FLAG_INIT;

static bool tx_fifo_full(void)
{
    return (mmio_read32(UART0_FR) & FR_TXFF) != 0;
}

// バッファから FIFO へ、入るだけ移す（tx_lock の中で）
static void tx_fill_fifo(void)
{
    while (tx_tail != tx_head && !tx_fifo_full()) {
        mmio_write32(UART0_DR, (uint8_t)tx_buf[tx_tail]);
        tx_tail = (tx_tail + 1) % TX_BUF_SIZE;
    }
}

// バッファの中身を、その場で全部 FIFO に書く（tx_lock の中で）
static void tx_drain(void)
{
    while (tx_tail != tx_head)
        tx_fill_fifo();
}

// UART に出す文字を、ほかの出力先（USB のコンソール、telnet）にも送る。fn はその出力先が使われている
// （端末が開かれている）とき true を返す。どれかが使われていれば、UART の送信バッファがいっぱいのとき
// UART に出す分を捨てる（UART の速さでほかの出力先の表示が遅くならないように）
#define MAX_MIRRORS 4
static bool (*tx_mirror[MAX_MIRRORS])(const char *s, size_t n);
static void (*tx_mirror_flush[MAX_MIRRORS])(void);
static int n_mirrors;
static uint64_t tx_dropped;

void uart_add_tx_mirror(bool (*fn)(const char *s, size_t n), void (*flush)(void))
{
    if (n_mirrors == MAX_MIRRORS)
        return;
    tx_mirror[n_mirrors] = fn;
    tx_mirror_flush[n_mirrors] = flush;
    n_mirrors++;
}

// コンソールに n 文字出す。1 文字ずつロックを取っていたときは、1 文字に数百サイクルかかり、画面いっぱいの絵
// （約 150KB）を出すのに 45ms かかった（2026-12-27、DOOM で）
void uart_write(const char *s, size_t n)
{
    if (klog_capture_active())      // 起動中の表示と、例外などの表示を記録する（os/kernel/klog.c。dmesg）
        for (size_t i = 0; i < n; i++)
            klog_console_char(s[i], tx_buffered);
    // 送信バッファを使う前（起動直後。コアは 1 つで、MMU を有効にする前のこともある）は、ロックを取らずに
    // 直接書く。キャッシュが無効なメモリでは排他アクセス（ldaxr・stxr）が成功しないことがあり、
    // 実機ではロックを取れずに止まった（QEMU では起きない）
    if (!tx_buffered) {
        for (size_t i = 0; i < n; i++) {
            while (tx_fifo_full())
                ;
            mmio_write32(UART0_DR, (uint8_t)s[i]);
        }
        return;
    }
    bool mirrored = false;
    for (int i = 0; i < n_mirrors; i++)
        mirrored |= tx_mirror[i](s, n);
    while (n > 0) {
        size_t k = n < 1024 ? n : 1024;     // 割り込みを止めておく長さの上限
        uint64_t daif = spin_lock_irq(&tx_lock);
        contap_track(s, k);     // 端末のモードを覚える（写しを開く・引き継ぐときに新しい端末へ送り直す。os/kernel/contap.c）
        for (size_t i = 0; i < k; i++) {
            uint32_t next = (tx_head + 1) % TX_BUF_SIZE;
            if (next == tx_tail) {
                if (mirrored) {
                    tx_dropped += k - i;
                    break;
                }
                // バッファがいっぱい: その場で FIFO に書いて空ける（割り込みを止めた場所から書いていることがある）
                tx_drain();
            }
            tx_buf[tx_head] = s[i];
            tx_head = next;
        }
        tx_fill_fifo();
        if (tx_tail != tx_head && !tx_irq_on) {
            // FIFO に入りきらなかった分は、送信割り込みで送る
            tx_irq_on = true;
            mmio_write32(UART0_IMSC, mmio_read32(UART0_IMSC) | INT_TX);
        }
        spin_unlock_irq(&tx_lock, daif);
        s += k;
        n -= k;
    }
}

void uart_putc(char c)
{
    uart_write(&c, 1);
}

// 送信割り込み（コア 0 の irq_dispatch から）
void uart_handle_irq(void)
{
    if (mmio_read32(UART0_MIS) & (INT_RX | INT_RT)) {
        uart_poll_rx();
        mmio_write32(UART0_ICR, INT_RX | INT_RT);
    }
    uint64_t daif = spin_lock_irq(&tx_lock);
    if (mmio_read32(UART0_MIS) & INT_TX) {
        tx_fill_fifo();
        if (tx_tail == tx_head) {
            tx_irq_on = false;
            mmio_write32(UART0_IMSC, mmio_read32(UART0_IMSC) & ~INT_TX);
        }
        mmio_write32(UART0_ICR, INT_TX);
    }
    spin_unlock_irq(&tx_lock, daif);
}

// 送信・受信の割り込みを使い始める（割り込みの準備ができてから、コア 0 で呼ぶ）
void uart_enable_irq(void)
{
    mmio_write32(UART0_IFLS, IFLS_TX_1_8 | IFLS_RX_1_2);
    mmio_write32(UART0_IMSC, mmio_read32(UART0_IMSC) | INT_RX | INT_RT);
    mmio_write32(IRQ_ENABLE_2, IRQ_UART);
    uint64_t daif = spin_lock_irq(&tx_lock);
    tx_buffered = true;
    spin_unlock_irq(&tx_lock, daif);
}

// 線の上に送り終わるまで待つ（リセットの前）
void uart_wait_sent(void)
{
    while (mmio_read32(UART0_FR) & FR_BUSY)
        ;
}

// 送信バッファの中身をすべて FIFO に移す（止まる前の表示などで使う）
void uart_flush(void)
{
    if (!tx_buffered)
        return;
    uint64_t daif = spin_lock_irq(&tx_lock);
    tx_drain();
    spin_unlock_irq(&tx_lock, daif);
    for (int i = 0; i < n_mirrors; i++)
        if (tx_mirror_flush[i])
            tx_mirror_flush[i]();
}

void uart_puts(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc(*s);
    }
}

void uart_puthex(uint64_t value)
{
    uart_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        uint32_t digit = (value >> shift) & 0xF;
        uart_putc(digit < 10 ? '0' + digit : 'a' + digit - 10);
    }
}

void uart_putdec(uint64_t value)
{
    char buf[20];
    int n = 0;
    do {
        buf[n++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (n > 0)
        uart_putc(buf[--n]);
}
