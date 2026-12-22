// USB シリアル（CDC-ACM）の送信（バルク IN）

#include "usb.h"
#include "mmio.h"
#include "timer.h"
#include "usb_int.h"

#define GRSTCTL_TXFNUM(n)       ((uint32_t)(n) << 6)
#define DXEPINT_INEPNAKEFF      (1U << 6)   // IN: SNAK が効いた（dwc2 の hw.h の DXEPINT_INEPNAKEFF）
#define DXEPINT_EPDISBLD        (1U << 1)   // エンドポイントを止めた
bool usb_dtr;                // ホストが端末を開いている（SET_CONTROL_LINE_STATE の DTR）
static uint8_t tx_buf[TX_BUF_SIZE];
uint32_t usb_tx_head, usb_tx_tail;
bool usb_tx_busy;
bool usb_tx_stalled;         // ホストが受け取らない（送信バッファがいっぱいのまま 0.5 秒）。進むまで捨てる
uint64_t usb_tx_dropped;

// ---- 送信（バルク IN） ----

// コントローラに渡したシリアルの送信（バルク IN）を取り消し、その TX FIFO を空にする（usb_lock の中で）。
// ホストが端末を閉じたとき: 閉じる前に渡した送信が残ると、開き直しても終わらず（2026-11-14 に実機で見た。
// パケットの残りの数も FIFO の空きも変わらない）、送信中の印（usb_tx_busy）が外れないので、USB シリアルに何も出なく
// なった。手順は Linux の drivers/usb/dwc2/gadget.c の dwc2_hsotg_ep_stop_xfr（IN）と dwc2_flush_tx_fifo:
// SNAK → INEPNAKEFF を待つ → EPDIS → EPDISBLD を待つ → その TX FIFO を flush
void usb_abort_tx(void)
{
    if (mmio_read32(DIEPCTL(EP_TX)) & DXEPCTL_EPENA) {
        mmio_write32(DIEPCTL(EP_TX), mmio_read32(DIEPCTL(EP_TX)) | DXEPCTL_SNAK);
        usb_wait_bits(DIEPINT(EP_TX), DXEPINT_INEPNAKEFF, DXEPINT_INEPNAKEFF, 1000);
        mmio_write32(DIEPCTL(EP_TX), mmio_read32(DIEPCTL(EP_TX)) | DXEPCTL_EPDIS | DXEPCTL_SNAK);
        usb_wait_bits(DIEPINT(EP_TX), DXEPINT_EPDISBLD, DXEPINT_EPDISBLD, 1000);
        mmio_write32(DIEPINT(EP_TX), DXEPINT_INEPNAKEFF | DXEPINT_EPDISBLD | DXEPINT_XFERCOMPL);
    }
    mmio_write32(GRSTCTL, GRSTCTL_TXFNUM(1) | GRSTCTL_TXFFLSH);     // EP_TX の TX FIFO（activate_endpoints の TXFNUM(1)）
    usb_wait_bits(GRSTCTL, GRSTCTL_TXFFLSH, 0, 1000);
    usb_tx_busy = false;
    usb_tx_stalled = false;
}

// 送信バッファの中身を、FIFO に収まる分だけ送る（usb_lock の中で）
void usb_start_tx(void)
{
    if (usb_tx_busy || !usb_configured || !usb_dtr || usb_tx_head == usb_tx_tail)
        return;
    uint32_t n = (usb_tx_head - usb_tx_tail) % TX_BUF_SIZE;
    if (n > TXFIFO1_WORDS * 4)
        n = TXFIFO1_WORDS * 4;
    uint32_t pkts = (n + usb_bulk_mps - 1) / usb_bulk_mps;
    mmio_write32(DIEPTSIZ(EP_TX), DXEPTSIZ_PKTCNT(pkts) | n);
    mmio_write32(DIEPCTL(EP_TX), mmio_read32(DIEPCTL(EP_TX)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
    for (uint32_t i = 0; i < n; i += 4) {
        uint32_t w = 0;
        for (uint32_t k = 0; k < 4 && i + k < n; k++) {
            w |= (uint32_t)tx_buf[usb_tx_tail] << (8 * k);
            usb_tx_tail = (usb_tx_tail + 1) % TX_BUF_SIZE;
        }
        mmio_write32(EPFIFO(EP_TX), w);
    }
    usb_tx_busy = true;
}

// コンソールの出力（uart_putc から）。端末が開かれていて、ホストが受け取っていれば true
// （受け取っていない（usb_tx_stalled）ときは false。UART の出力をいつもどおり待たせる）
bool usb_putc(char c)
{
    if (!usb_configured || !usb_dtr)
        return false;
    uint64_t deadline = 0;
    for (;;) {
        uint64_t daif = spin_lock_irq(&usb_lock);
        uint32_t next = (usb_tx_head + 1) % TX_BUF_SIZE;
        if (next != usb_tx_tail || usb_tx_stalled) {
            if (next != usb_tx_tail) {
                tx_buf[usb_tx_head] = (uint8_t)c;
                usb_tx_head = next;
            } else {
                usb_tx_dropped++;
            }
            usb_start_tx();
            bool active = !usb_tx_stalled;
            spin_unlock_irq(&usb_lock, daif);
            return active;
        }
        spin_unlock_irq(&usb_lock, daif);
        // いっぱい: 送り終わるのを待つ。割り込みを止めた場所やほかのコアから呼ばれることもあるので、
        // 割り込みの処理を自分で呼ぶ
        uint64_t now = timer_now_us();
        if (!deadline)
            deadline = now + 500000;
        else if (now > deadline)
            usb_tx_stalled = true;
        usb_handle_irq();
        if (!usb_configured || !usb_dtr)
            return false;
    }
}

// 送信バッファの中身を送り切る（最大 200ms。割り込みを止めた場所からも呼ぶので、割り込みの処理を自分で呼ぶ）
void usb_flush(void)
{
    if (!usb_ready)
        return;
    uint64_t end = timer_now_us() + 200000;
    while ((usb_tx_busy || usb_tx_head != usb_tx_tail) && usb_configured && usb_dtr && !usb_tx_stalled && timer_now_us() < end)
        usb_handle_irq();
}
