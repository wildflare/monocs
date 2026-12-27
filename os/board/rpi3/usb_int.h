// USB の機器のドライバの中だけの宣言: usb.c・usb_ep0.c・usb_eth.c・usb_serial.c
// ほかの部分は usb.h を読む

#pragma once

#include <stddef.h>
#include "../../kernel/spin.h"
#include "mmio.h"

#define USB_BASE        0x3F980000UL    // バスアドレス 0x7E980000
#define GRSTCTL         (USB_BASE + 0x010)
// 機器側のレジスタ
#define DCFG            (USB_BASE + 0x800)
#define DAINTMSK        (USB_BASE + 0x81C)
#define DIEPCTL(n)      (USB_BASE + 0x900 + (n) * 0x20)
#define DIEPINT(n)      (USB_BASE + 0x908 + (n) * 0x20)
#define DIEPTSIZ(n)     (USB_BASE + 0x910 + (n) * 0x20)
#define DOEPCTL(n)      (USB_BASE + 0xB00 + (n) * 0x20)
#define DOEPTSIZ(n)     (USB_BASE + 0xB10 + (n) * 0x20)
#define EPFIFO(n)       (USB_BASE + 0x1000 + (n) * 0x1000)
#define GRSTCTL_TXFFLSH         (1U << 5)
#define DCFG_DEVADDR_MASK       (0x7FU << 4)
#define DXEPCTL_EPENA           (1U << 31)
#define DXEPCTL_EPDIS           (1U << 30)
#define DXEPCTL_SETD0PID        (1U << 28)
#define DXEPCTL_SNAK            (1U << 27)
#define DXEPCTL_CNAK            (1U << 26)
#define DXEPCTL_TXFNUM(x)       ((x) << 22)
#define DXEPCTL_EPTYPE_BULK     (2U << 18)
#define DXEPCTL_USBACTEP        (1U << 15)
#define DXEPINT_XFERCOMPL       (1U << 0)
#define DXEPINT_SETUP           (1U << 3)
#define DXEPTSIZ_PKTCNT(x)      ((x) << 19)
#define DAINT_IN(n)             (1U << (n))
#define DAINT_OUT(n)            (1U << ((n) + 16))
// エンドポイント: 0 = 制御。ACM: 1 IN = バルク（送信）、2 OUT = バルク（受信）、3 IN = 割り込み（通知。使わない）。
// ECM: 4 IN・4 OUT = バルク（イーサネットのフレーム）、5 IN = 割り込み（通知: つながった）
#define EP_TX           1
#define EP_RX           2
#define EP_ETH          4
#define EP_ETH_NOTIFY   5
// インターフェース: 0・1 = ACM（通信・データ）、2・3 = ECM（通信・データ。データは代替設定 1 で使う）
#define IF_ETH_COMM     2

#define TXFIFO1_WORDS   1024    // ACM の送信（バルク IN）。1 回の転送はこの大きさまで
#define ETH_FRAME_MAX   1514
#define TX_BUF_SIZE (64 * 1024)

// ---- エンドポイントの操作（ctl は DIEPCTL(n) か DOEPCTL(n)） ----

// 転送を始める（大きさは先に DIEPTSIZ・DOEPTSIZ に）
static inline void usb_ep_start(uintptr_t ctl)
{
    mmio_write32(ctl, mmio_read32(ctl) | DXEPCTL_EPENA | DXEPCTL_CNAK);
}

// 動いていれば止める
static inline void usb_ep_disable(uintptr_t ctl)
{
    if (mmio_read32(ctl) & DXEPCTL_EPENA)
        mmio_write32(ctl, DXEPCTL_EPDIS | DXEPCTL_SNAK);
}

// ---- usb.c ----
extern atomic_flag usb_lock;
extern bool usb_ready;
extern bool usb_configured;
extern uint32_t usb_bulk_mps;
bool usb_wait_bits(uintptr_t reg, uint32_t mask, uint32_t want, uint32_t timeout_us);
void usb_fifo_write(int ep, const uint8_t *p, uint32_t len);
#define USB_TXFIFO_ALL  0x10
void usb_flush_tx_fifo(uint32_t fifo);      // 送信の FIFO を空にする（番号か USB_TXFIFO_ALL）

// ---- usb_ep0.c ----
extern uint8_t usb_setup_pkt[8];
extern uint8_t usb_ep0_buf[64];
extern uint32_t usb_ep0_out_len;
void usb_ep0_arm_out(void);
void usb_ep0_in_done(void);
void usb_ep0_out_done(uint32_t i);

// ---- usb_eth.c ----
extern bool usb_eth_on;
extern uint8_t usb_eth_rx_frame[2048];
extern uint32_t usb_eth_rx_len;
extern uint64_t usb_eth_rx_frames, usb_eth_tx_frames, usb_eth_rx_dropped, usb_eth_tx_dropped;
void usb_eth_set_alt(int alt);
void usb_eth_rx_done(void);
void usb_eth_tx_done(void);
void usb_eth_deliver(void);

// ---- usb_serial.c ----
extern bool usb_dtr;
extern uint32_t usb_tx_head, usb_tx_tail;
extern bool usb_tx_busy;
extern bool usb_tx_stalled;
extern uint64_t usb_tx_dropped;
void usb_abort_tx(void);
void usb_start_tx(void);
bool usb_write(const char *s, size_t n);
void usb_flush(void);
