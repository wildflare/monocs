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
#include "bcm2837.h"
#include "mmio.h"
#include "../../kernel/spin.h"

#include <stdatomic.h>

// UART0_FR のビット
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

// GPFSEL の機能番号（6.2 節 表 6-2）
#define GPFSEL_ALT0     4U

// UART の基準クロック。config.txt の init_uart_clock=48000000 に合わせる。
// QEMU はボーレート設定を無視するので、この値は実機向け。
#define UART_CLOCK_HZ   48000000U
// 起動時のボーレート。上限の 3Mbps（分周比 1、誤差なし）。実機（ジャンパー線、Pi 5 の ttyAMA0）で
// 200KB の表示が化けずに届くことを確かめた（2026-11-06）。ファームウェアのログは 115200bps のまま。
// 動いている途中で変えるシェルの baud コマンドは、2026-12-15 に消した（docs/simplify.md の C5）。変えるならここ
#define UART_BAUD       3000000U

// ボーレートの分周比を設定する（UART を止めた状態で呼ぶ）。
// 分周比 = UART_CLOCK_HZ / (16 * baud)。小数部は 1/64 単位で四捨五入する（13.4 節 UART_IBRD・FBRD）。
// 例: 115200bps は IBRD = 26、FBRD = 3。上限は 1 倍（UART_CLOCK_HZ / 16 = 3Mbps）
static bool set_divisor(uint32_t baud)
{
    uint64_t div64 = ((uint64_t)UART_CLOCK_HZ * 4 + baud / 2) / baud;
    if (div64 < 64 || (div64 >> 6) > 0xFFFF)
        return false;
    mmio_write32(UART0_IBRD, (uint32_t)(div64 >> 6));
    mmio_write32(UART0_FBRD, (uint32_t)(div64 & 0x3F));
    return true;
}

void uart_init(void)
{
    // 設定中は UART を止める
    mmio_write32(UART0_CR, 0);

    // GPIO14（TXD0）、GPIO15（RXD0）を ALT0 にする。GPFSEL1 は 1 ピン 3 ビット。
    uint32_t sel = mmio_read32(GPFSEL1);
    sel &= ~((7U << 12) | (7U << 15));
    sel |= (GPFSEL_ALT0 << 12) | (GPFSEL_ALT0 << 15);
    mmio_write32(GPFSEL1, sel);

    // GPIO14（TXD0）のプルアップ／プルダウンを無効にし、GPIO15（RXD0）はプルアップにする
    // （6.1 節 GPPUD・GPPUDCLKn の手順。GPPUD は 0 = なし、2 = プルアップ）。線を外して USB だけで
    // 使うとき、受信の端子が浮いて雑音を文字として受け取らないように（送らないときの線の状態は High）
    mmio_write32(GPPUD, 0);
    delay_cycles(150);
    mmio_write32(GPPUDCLK0, 1U << 14);
    delay_cycles(150);
    mmio_write32(GPPUDCLK0, 0);
    mmio_write32(GPPUD, 2);
    delay_cycles(150);
    mmio_write32(GPPUDCLK0, 1U << 15);
    delay_cycles(150);
    mmio_write32(GPPUDCLK0, 0);
    mmio_write32(GPPUD, 0);

    // 保留中の割り込みをすべてクリアする
    mmio_write32(UART0_ICR, 0x7FF);

    set_divisor(UART_BAUD);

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

// UART に出す文字を、ほかの出力先（USB のコンソール、telnet）にも送る。fn はその出力先が使われている
// （端末が開かれている）とき true を返す。どれかが使われていれば、UART の送信バッファがいっぱいのとき
// UART に出す分を捨てる（UART の速さでほかの出力先の表示が遅くならないように）
#define MAX_MIRRORS 4
static bool (*tx_mirror[MAX_MIRRORS])(char c);
static void (*tx_mirror_flush[MAX_MIRRORS])(void);
static int n_mirrors;
static uint64_t tx_dropped;

void uart_add_tx_mirror(bool (*fn)(char c), void (*flush)(void))
{
    if (n_mirrors == MAX_MIRRORS)
        return;
    tx_mirror[n_mirrors] = fn;
    tx_mirror_flush[n_mirrors] = flush;
    n_mirrors++;
}

void uart_putc(char c)
{
    if (klog_capture_active())      // 起動中の表示と、例外などの表示を記録する（os/kernel/klog.c。dmesg）
        klog_console_char(c, tx_buffered);
    // 送信バッファを使う前（起動直後。コアは 1 つで、MMU を有効にする前のこともある）は、ロックを取らずに
    // 直接書く。キャッシュが無効なメモリでは排他アクセス（ldaxr・stxr）が成功しないことがあり、
    // 実機ではロックを取れずに止まった（QEMU では起きない）
    if (!tx_buffered) {
        while (tx_fifo_full())
            ;
        mmio_write32(UART0_DR, (uint8_t)c);
        return;
    }
    bool mirrored = false;
    for (int i = 0; i < n_mirrors; i++)
        mirrored |= tx_mirror[i](c);
    uint64_t daif = spin_lock_irq(&tx_lock);
    contap_track(c);        // 端末のモードを覚える（写しを開く・引き継ぐときに新しい端末へ送り直す。os/kernel/contap.c）
    uint32_t next = (tx_head + 1) % TX_BUF_SIZE;
    if (next == tx_tail && mirrored) {
        tx_dropped++;
        spin_unlock_irq(&tx_lock, daif);
        return;
    }
    if (next == tx_tail) {
        // バッファがいっぱい: その場で FIFO に書いて空ける（割り込みを止めた場所から書いていることがある）
        while (tx_tail != tx_head) {
            while (tx_fifo_full())
                ;
            tx_fill_fifo();
        }
    }
    tx_buf[tx_head] = c;
    tx_head = next;
    tx_fill_fifo();
    if (tx_tail != tx_head && !tx_irq_on) {
        // FIFO に入りきらなかった分は、送信割り込みで送る
        tx_irq_on = true;
        mmio_write32(UART0_IMSC, mmio_read32(UART0_IMSC) | INT_TX);
    }
    spin_unlock_irq(&tx_lock, daif);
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
    while (mmio_read32(UART0_FR) & (1U << 3))  // FR の BUSY
        ;
}

// 送信バッファの中身をすべて FIFO に移す（止まる前の表示などで使う）
void uart_flush(void)
{
    if (!tx_buffered)
        return;
    uint64_t daif = spin_lock_irq(&tx_lock);
    while (tx_tail != tx_head) {
        while (tx_fifo_full())
            ;
        tx_fill_fifo();
    }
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
