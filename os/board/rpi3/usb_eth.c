// USB イーサネット（CDC-ECM）の送り受け

#include <string.h>
#include "usb.h"
#include "mmio.h"
#include "../../net/net.h"
#include "usb_int.h"

// ECM（USB イーサネット）
bool usb_eth_on;         // データインターフェースが代替設定 1（ホストが使っている）
#define ETH_Q   128             // 送信待ちのフレーム（32 では、TCP の送信バッファ（44 個分）がひと続きに来るとあふれて送り直しになった。2 の累乗）
static uint8_t eth_txq[ETH_Q][ETH_FRAME_MAX];
static uint16_t eth_txq_len[ETH_Q];
static uint32_t eth_txq_head, eth_txq_tail;
static bool usb_eth_tx_busy, usb_eth_tx_zlp;
uint8_t usb_eth_rx_frame[2048];
uint32_t usb_eth_rx_len;
static uint8_t usb_eth_rxq[ETH_RQ][ETH_FRAME_MAX];
static uint16_t usb_eth_rxq_len[ETH_RQ];
static uint32_t usb_eth_rxq_head, usb_eth_rxq_tail;
uint64_t usb_eth_rx_frames, usb_eth_tx_frames, usb_eth_rx_dropped, usb_eth_tx_dropped;

static void usb_eth_arm_rx(void)
{
    // 1 フレーム（短いパケットで終わる）を最大 2048 バイトまで受け取る
    mmio_write32(DOEPTSIZ(EP_ETH), DXEPTSIZ_PKTCNT(2048 / usb_bulk_mps) | 2048);
    mmio_write32(DOEPCTL(EP_ETH), mmio_read32(DOEPCTL(EP_ETH)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
}

// データインターフェースの代替設定（0 = 止める、1 = 使う）
void usb_eth_set_alt(int alt)
{
    eth_txq_head = eth_txq_tail = 0;
    usb_eth_tx_busy = usb_eth_tx_zlp = false;
    usb_eth_rx_len = 0;
    if (alt != 1) {
        usb_eth_on = false;
        for (int in = 0; in < 2; in++) {
            uintptr_t ctl = in ? DIEPCTL(EP_ETH) : DOEPCTL(EP_ETH);
            if (mmio_read32(ctl) & DXEPCTL_EPENA)
                mmio_write32(ctl, DXEPCTL_EPDIS | DXEPCTL_SNAK);
            mmio_write32(ctl, mmio_read32(ctl) & ~DXEPCTL_USBACTEP);
        }
        return;
    }
    mmio_write32(DIEPCTL(EP_ETH), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_BULK | DXEPCTL_TXFNUM(3) |
                                  DXEPCTL_SETD0PID | DXEPCTL_SNAK | usb_bulk_mps);
    mmio_write32(DOEPCTL(EP_ETH), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_BULK | DXEPCTL_SETD0PID | usb_bulk_mps);
    usb_eth_arm_rx();
    usb_eth_on = true;
    // NETWORK_CONNECTION（つながった）を通知する（ECM 1.2 6.3.1。Linux の cdc_ether はこれでリンクを上げる）
    static const uint8_t notify[8] = { 0xA1, 0x00, 0x01, 0x00, IF_ETH_COMM, 0x00, 0x00, 0x00 };
    mmio_write32(DIEPTSIZ(EP_ETH_NOTIFY), DXEPTSIZ_PKTCNT(1) | sizeof(notify));
    mmio_write32(DIEPCTL(EP_ETH_NOTIFY), mmio_read32(DIEPCTL(EP_ETH_NOTIFY)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
    usb_fifo_write(EP_ETH_NOTIFY, notify, sizeof(notify));
}

// 送信待ちの先頭のフレームを送る（usb_lock の中で）
static void usb_eth_start_tx(void)
{
    if (usb_eth_tx_busy || !usb_eth_on || eth_txq_head == eth_txq_tail)
        return;
    uint32_t k = eth_txq_tail % ETH_Q;
    uint32_t len = eth_txq_len[k];
    mmio_write32(DIEPTSIZ(EP_ETH), DXEPTSIZ_PKTCNT((len + usb_bulk_mps - 1) / usb_bulk_mps) | len);
    mmio_write32(DIEPCTL(EP_ETH), mmio_read32(DIEPCTL(EP_ETH)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
    usb_fifo_write(EP_ETH, eth_txq[k], len);
    eth_txq_tail++;
    usb_eth_tx_busy = true;
    usb_eth_tx_zlp = len % usb_bulk_mps == 0;   // 最大パケット長の倍数なら、長さ 0 のパケットでフレームの終わりを示す
    usb_eth_tx_frames++;
}

bool usb_eth_active(void)
{
    return usb_eth_on;
}

bool usb_eth_send(const void *frame, uint32_t len)
{
    if (!usb_eth_on || len == 0 || len > ETH_FRAME_MAX)
        return false;
    uint64_t daif = spin_lock_irq(&usb_lock);
    bool ok = usb_eth_on && eth_txq_head - eth_txq_tail < ETH_Q;
    if (ok) {
        uint32_t k = eth_txq_head % ETH_Q;
        memcpy(eth_txq[k], frame, len);
        eth_txq_len[k] = (uint16_t)len;
        eth_txq_head++;
        usb_eth_start_tx();
    } else {
        usb_eth_tx_dropped++;
    }
    spin_unlock_irq(&usb_lock, daif);
    return ok;
}

// 1 フレームを受け取った。ロックの外で net_input に渡すため、待ち行列に入れる
void usb_eth_rx_done(void)
{
    if (usb_eth_rx_len >= 14 && usb_eth_rx_len <= ETH_FRAME_MAX && usb_eth_rxq_head - usb_eth_rxq_tail < ETH_RQ) {
        uint32_t k = usb_eth_rxq_head % ETH_RQ;
        memcpy(usb_eth_rxq[k], usb_eth_rx_frame, usb_eth_rx_len);
        usb_eth_rxq_len[k] = (uint16_t)usb_eth_rx_len;
        usb_eth_rxq_head++;
        usb_eth_rx_frames++;
    } else if (usb_eth_rx_len) {
        usb_eth_rx_dropped++;
    }
    usb_eth_rx_len = 0;
    usb_eth_arm_rx();
}

// 1 フレームを送り終えた: 要れば長さ 0 のパケットを足し、なければ次のフレームへ
void usb_eth_tx_done(void)
{
    if (usb_eth_tx_zlp) {
        usb_eth_tx_zlp = false;
        mmio_write32(DIEPTSIZ(EP_ETH), DXEPTSIZ_PKTCNT(1));
        mmio_write32(DIEPCTL(EP_ETH), mmio_read32(DIEPCTL(EP_ETH)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
    } else {
        usb_eth_tx_busy = false;
        usb_eth_start_tx();
    }
}

// 受け取ったフレームをネットワークの処理に渡す（ロックの外で呼ぶ。返事は usb_eth_send で送る）
void usb_eth_deliver(void)
{
    for (;;) {
        static uint8_t frame[ETH_FRAME_MAX];
        uint32_t len = 0;
        uint64_t daif = spin_lock_irq(&usb_lock);
        if (usb_eth_rxq_tail != usb_eth_rxq_head) {
            uint32_t k = usb_eth_rxq_tail % ETH_RQ;
            len = usb_eth_rxq_len[k];
            memcpy(frame, usb_eth_rxq[k], len);
            usb_eth_rxq_tail++;
        }
        spin_unlock_irq(&usb_lock, daif);
        if (!len)
            break;
        net_input(frame, len);
    }
}
