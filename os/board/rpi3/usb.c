// USB（Synopsys DesignWare Hi-Speed USB 2.0 OTG、DWC2）を機器側（ガジェット）として使う。
// 2 つの機能を持つ複合機器: USB シリアル（CDC-ACM。コンソール。Pi 5 などからは /dev/ttyACM0）と、
// USB イーサネット（CDC-ECM。ホストからはネットワークのインターフェースに見える。os/net/net.c）。
//
// 出典: BCM2835 ARM Peripherals には USB のレジスタの説明がない。レジスタとビットは Linux の
//       drivers/usb/dwc2/hw.h（v6.12）、初期化の手順は同じく gadget.c（dwc2_hsotg_core_init_disconnected）
//       と core.c（dwc2_core_reset）による。割り込みは GPU 割り込みの 9 番（Linux の bcm283x.dtsi の
//       usb@7e980000、interrupts = <1 9>）。コントローラの電源はメールボックスの Set power state（デバイス 3）。
//       記述子とリクエストは USB 2.0 仕様 9 章、CDC 1.2 と PSTN 1.2（ACM）、ECM 1.2（イーサネット）、
//       IAD（Interface Association Descriptor ECN）。定数は Linux の include/uapi/linux/usb/cdc.h と照らした。
//
// 方式: DMA を使わないスレーブモード。受信は RX FIFO の割り込み（RXFLVL）で読み、
//       送信は TX FIFO（エンドポイントごとの専用 FIFO）に直接書く。
//       受け取った文字は UART と同じ受信バッファに入れ（uart_rx_push）、UART に出す文字を USB にも送る
//       （uart_add_tx_mirror）。ホストが端末を開いていない（DTR が立っていない）間の出力は捨てる。

#include <stdio.h>
#include <string.h>
#include "usb.h"
#include "../../kernel/klog.h"
#include "bcm2837.h"
#include "mailbox.h"
#include "mmio.h"
#include "timer.h"
#include "uart.h"
#include "../../net/net.h"
#include "usb_int.h"

// コアのグローバルレジスタ
#define GOTGCTL         (USB_BASE + 0x000)
#define GAHBCFG         (USB_BASE + 0x008)
#define GUSBCFG         (USB_BASE + 0x00C)
#define GINTSTS         (USB_BASE + 0x014)
#define GINTMSK         (USB_BASE + 0x018)
#define GRXSTSP         (USB_BASE + 0x020)
#define GRXFSIZ         (USB_BASE + 0x024)
#define GNPTXFSIZ       (USB_BASE + 0x028)
#define GSNPSID         (USB_BASE + 0x040)
#define DPTXFSIZN(n)    (USB_BASE + 0x104 + ((n) - 1) * 4)
#define DCTL            (USB_BASE + 0x804)
#define DSTS            (USB_BASE + 0x808)
#define DIEPMSK         (USB_BASE + 0x810)
#define DOEPMSK         (USB_BASE + 0x814)
#define DAINT           (USB_BASE + 0x818)
#define DTXFSTS(n)      (USB_BASE + 0x918 + (n) * 0x20)     // IN の FIFO の空き（語。dwc2 の hw.h）
#define DOEPINT(n)      (USB_BASE + 0xB08 + (n) * 0x20)
#define PCGCTL          (USB_BASE + 0xE00)
#define GAHBCFG_GLBL_INTR_EN    (1U << 0)
#define GUSBCFG_FORCEDEVMODE    (1U << 30)
#define GUSBCFG_FORCEHOSTMODE   (1U << 29)
#define GUSBCFG_HNPCAP          (1U << 9)
#define GUSBCFG_SRPCAP          (1U << 8)
#define GUSBCFG_TOUTCAL_MASK    (7U << 0)
#define GRSTCTL_AHBIDLE         (1U << 31)
#define GRSTCTL_TXFNUM_ALL      (0x10U << 6)
#define GRSTCTL_RXFFLSH         (1U << 4)
#define GRSTCTL_CSFTRST         (1U << 0)
#define GINTSTS_OEPINT          (1U << 19)
#define GINTSTS_IEPINT          (1U << 18)
#define GINTSTS_ENUMDONE        (1U << 13)
#define GINTSTS_USBRST          (1U << 12)
#define GINTSTS_RXFLVL          (1U << 4)
#define GINTSTS_CURMODE_HOST    (1U << 0)
#define GRXSTS_EPNUM(v)         ((v) & 0xF)
#define GRXSTS_BYTECNT(v)       (((v) >> 4) & 0x7FF)
#define GRXSTS_PKTSTS(v)        (((v) >> 17) & 0xF)
#define PKTSTS_OUTRX            2
#define PKTSTS_SETUPRX          6
#define DCFG_EPMISCNT(x)        ((x) << 18)
#define DCTL_CGOUTNAK           (1U << 10)
#define DCTL_CGNPINNAK          (1U << 8)
#define DCTL_SFTDISCON          (1U << 1)
#define DSTS_ENUMSPD(v)         (((v) >> 1) & 3)
#define DSTS_ENUMSPD_HS         0
#define MBOX_DEVICE_USB 3
// FIFO の配置（32 ビット語。合計は GHWCFG3 の 4080 語まで）
#define RXFIFO_WORDS    1024
#define TXFIFO0_WORDS   64
#define TXFIFO2_WORDS   16      // ACM の通知（割り込み IN）
#define TXFIFO3_WORDS   512     // ECM の送信（フレーム 1 つ、最大 1514 バイト）
#define TXFIFO4_WORDS   16      // ECM の通知
// 状態。IRQ（コア 0）と送信（どのコアからも）で共有するので、usb_lock（割り込みを止めて取る）で守る
atomic_flag usb_lock = ATOMIC_FLAG_INIT;
bool usb_ready;          // usb_init が成功した
bool usb_configured;         // SET_CONFIGURATION を受けた
uint32_t usb_bulk_mps;       // 512（High Speed）か 64（Full Speed）
static uint32_t rx_buf_words[512 / 4];

bool usb_wait_bits(uintptr_t reg, uint32_t mask, uint32_t want, uint32_t timeout_us)
{
    uint64_t end = timer_now_us() + timeout_us;
    while ((mmio_read32(reg) & mask) != want)
        if (timer_now_us() > end)
            return false;
    return true;
}

static void delay_us(uint32_t us)
{
    uint64_t end = timer_now_us() + us;
    while (timer_now_us() < end)
        ;
}

// FIFO にバイト列を書く（語単位。端数は 0 で埋める）
void usb_fifo_write(int ep, const uint8_t *p, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4) {
        uint32_t w = 0;
        for (uint32_t k = 0; k < 4 && i + k < len; k++)
            w |= (uint32_t)p[i + k] << (8 * k);
        mmio_write32(EPFIFO(ep), w);
    }
}

// ---- 割り込み ----

static void bus_reset(void)
{
    if (usb_configured)
        klog_printf("usb: bus reset (the host reconnected or went away)");
    usb_configured = false;
    usb_dtr = false;
    usb_tx_busy = false;
    usb_tx_stalled = false;
    usb_tx_head = usb_tx_tail = 0;
    mmio_write32(DCFG, mmio_read32(DCFG) & ~DCFG_DEVADDR_MASK);
    mmio_write32(GRSTCTL, GRSTCTL_TXFNUM_ALL | GRSTCTL_TXFFLSH);
    usb_wait_bits(GRSTCTL, GRSTCTL_TXFFLSH, 0, 1000);
    usb_eth_set_alt(0);
    for (int n = 1; n <= 5; n++) {
        if (mmio_read32(DIEPCTL(n)) & DXEPCTL_EPENA)
            mmio_write32(DIEPCTL(n), DXEPCTL_EPDIS | DXEPCTL_SNAK);
        if (mmio_read32(DOEPCTL(n)) & DXEPCTL_EPENA)
            mmio_write32(DOEPCTL(n), DXEPCTL_EPDIS | DXEPCTL_SNAK);
    }
    mmio_write32(DAINTMSK, DAINT_IN(0) | DAINT_OUT(0));
    usb_ep0_arm_out();
}

// RX FIFO から 1 つ取り出す
static void read_rx_fifo(void)
{
    uint32_t st = mmio_read32(GRXSTSP);
    int ep = GRXSTS_EPNUM(st);
    uint32_t cnt = GRXSTS_BYTECNT(st);
    uint32_t words = (cnt + 3) / 4;
    switch (GRXSTS_PKTSTS(st)) {
    case PKTSTS_SETUPRX: {
        uint32_t w0 = mmio_read32(EPFIFO(0)), w1 = mmio_read32(EPFIFO(0));
        memcpy(usb_setup_pkt, &w0, 4);
        memcpy(usb_setup_pkt + 4, &w1, 4);
        return;
    }
    case PKTSTS_OUTRX:
        for (uint32_t i = 0; i < words; i++) {
            uint32_t w = mmio_read32(EPFIFO(0));
            if (i < sizeof(rx_buf_words) / 4)
                rx_buf_words[i] = w;
        }
        if (cnt > sizeof(rx_buf_words))
            cnt = sizeof(rx_buf_words);
        if (ep == 0) {
            memcpy(usb_ep0_buf, rx_buf_words, cnt < sizeof(usb_ep0_buf) ? cnt : sizeof(usb_ep0_buf));
            usb_ep0_out_len = cnt;
        } else if (ep == EP_RX && cnt) {
            uart_rx_push((const char *)rx_buf_words, cnt);
        } else if (ep == EP_ETH && cnt) {
            if (usb_eth_rx_len + cnt <= sizeof(usb_eth_rx_frame))
                memcpy(usb_eth_rx_frame + usb_eth_rx_len, rx_buf_words, cnt);
            usb_eth_rx_len += cnt;
        }
        return;
    default: // OUT・SETUP の完了など（データなし）
        for (uint32_t i = 0; i < words; i++)
            mmio_read32(EPFIFO(0));
        return;
    }
}

// エンドポイントの割り込みの要因を読んで消す（転送が終わったかなど）
static uint32_t take_int(uintptr_t reg)
{
    uint32_t i = mmio_read32(reg);
    mmio_write32(reg, i);
    return i;
}

// ホストからの転送が終わった（OUT）
static void handle_out(void)
{
    uint32_t daint = mmio_read32(DAINT);
    if (daint & DAINT_OUT(0))
        usb_ep0_out_done(take_int(DOEPINT(0)));
    if (daint & DAINT_OUT(EP_RX)) {
        if (take_int(DOEPINT(EP_RX)) & DXEPINT_XFERCOMPL) {
            mmio_write32(DOEPTSIZ(EP_RX), DXEPTSIZ_PKTCNT(1) | usb_bulk_mps);
            mmio_write32(DOEPCTL(EP_RX), mmio_read32(DOEPCTL(EP_RX)) | DXEPCTL_EPENA | DXEPCTL_CNAK);
        }
    }
    if (daint & DAINT_OUT(EP_ETH)) {
        if ((take_int(DOEPINT(EP_ETH)) & DXEPINT_XFERCOMPL) && usb_eth_on)
            usb_eth_rx_done();
    }
}

// ホストへの転送が終わった（IN）
static void handle_in(void)
{
    uint32_t daint = mmio_read32(DAINT);
    if ((daint & DAINT_IN(0)) && (take_int(DIEPINT(0)) & DXEPINT_XFERCOMPL))
        usb_ep0_in_done();
    if ((daint & DAINT_IN(EP_ETH)) && (take_int(DIEPINT(EP_ETH)) & DXEPINT_XFERCOMPL))
        usb_eth_tx_done();
    if ((daint & DAINT_IN(EP_TX)) && (take_int(DIEPINT(EP_TX)) & DXEPINT_XFERCOMPL)) {
        usb_tx_busy = false;
        usb_tx_stalled = false;
        usb_start_tx();
    }
}

void usb_handle_irq(void)
{
    uint64_t daif = spin_lock_irq(&usb_lock);
    uint32_t sts = mmio_read32(GINTSTS) & mmio_read32(GINTMSK);

    if (sts & GINTSTS_USBRST) {
        mmio_write32(GINTSTS, GINTSTS_USBRST);
        bus_reset();
    }
    if (sts & GINTSTS_ENUMDONE) {
        mmio_write32(GINTSTS, GINTSTS_ENUMDONE);
        usb_bulk_mps = DSTS_ENUMSPD(mmio_read32(DSTS)) == DSTS_ENUMSPD_HS ? 512 : 64;
        mmio_write32(DIEPCTL(0), 0);    // 最大パケット長 64
        mmio_write32(DCTL, mmio_read32(DCTL) | DCTL_CGOUTNAK | DCTL_CGNPINNAK);
    }
    while (mmio_read32(GINTSTS) & GINTSTS_RXFLVL)
        read_rx_fifo();
    if (sts & GINTSTS_OEPINT)
        handle_out();
    if (sts & GINTSTS_IEPINT)
        handle_in();
    spin_unlock_irq(&usb_lock, daif);
    usb_eth_deliver();
}

// ---- 初期化 ----

static bool core_reset(void)
{
    if (!usb_wait_bits(GRSTCTL, GRSTCTL_AHBIDLE, GRSTCTL_AHBIDLE, 100000))
        return false;
    mmio_write32(GRSTCTL, GRSTCTL_CSFTRST);
    if (!usb_wait_bits(GRSTCTL, GRSTCTL_CSFTRST, 0, 100000))
        return false;
    return usb_wait_bits(GRSTCTL, GRSTCTL_AHBIDLE, GRSTCTL_AHBIDLE, 100000);
}

bool usb_init(void)
{
    uint32_t state;
    if (!mailbox_set_power(MBOX_DEVICE_USB, true, &state) || !(state & 1))
        return false;
    if ((mmio_read32(GSNPSID) & 0xFFFF0000) != 0x4F540000)  // "OT"（DWC2）
        return false;

    mmio_write32(GAHBCFG, 0);   // 割り込みを止める
    if (!core_reset())
        return false;
    // 機器側に固定する（ファームウェアはホスト側に固定している）。切り替えには最大 25ms かかる（Linux の dwc2_force_mode）
    uint32_t usbcfg = mmio_read32(GUSBCFG);
    usbcfg &= ~(GUSBCFG_FORCEHOSTMODE | GUSBCFG_HNPCAP | GUSBCFG_SRPCAP | GUSBCFG_TOUTCAL_MASK);
    usbcfg |= GUSBCFG_FORCEDEVMODE | 7;
    mmio_write32(GUSBCFG, usbcfg);
    if (!usb_wait_bits(GINTSTS, GINTSTS_CURMODE_HOST, 0, 110000))
        return false;
    mmio_write32(PCGCTL, 0);

    mmio_write32(DCTL, DCTL_SFTDISCON);     // 準備ができるまで切り離しておく
    mmio_write32(DCFG, DCFG_EPMISCNT(1));   // High Speed、アドレス 0

    // FIFO の配置
    mmio_write32(GRXFSIZ, RXFIFO_WORDS);
    mmio_write32(GNPTXFSIZ, TXFIFO0_WORDS << 16 | RXFIFO_WORDS);
    mmio_write32(DPTXFSIZN(1), TXFIFO1_WORDS << 16 | (RXFIFO_WORDS + TXFIFO0_WORDS));
    mmio_write32(DPTXFSIZN(2), TXFIFO2_WORDS << 16 | (RXFIFO_WORDS + TXFIFO0_WORDS + TXFIFO1_WORDS));
    mmio_write32(DPTXFSIZN(3), TXFIFO3_WORDS << 16 |
                                   (RXFIFO_WORDS + TXFIFO0_WORDS + TXFIFO1_WORDS + TXFIFO2_WORDS));
    mmio_write32(DPTXFSIZN(4), TXFIFO4_WORDS << 16 | (RXFIFO_WORDS + TXFIFO0_WORDS + TXFIFO1_WORDS +
                                                      TXFIFO2_WORDS + TXFIFO3_WORDS));
    mmio_write32(GRSTCTL, GRSTCTL_TXFNUM_ALL | GRSTCTL_TXFFLSH);
    usb_wait_bits(GRSTCTL, GRSTCTL_TXFFLSH, 0, 1000);
    mmio_write32(GRSTCTL, GRSTCTL_RXFFLSH);
    usb_wait_bits(GRSTCTL, GRSTCTL_RXFFLSH, 0, 1000);

    mmio_write32(GINTSTS, 0xFFFFFFFF);
    mmio_write32(GINTMSK, GINTSTS_USBRST | GINTSTS_ENUMDONE | GINTSTS_RXFLVL |
                          GINTSTS_OEPINT | GINTSTS_IEPINT);
    mmio_write32(DIEPMSK, DXEPINT_XFERCOMPL);
    mmio_write32(DOEPMSK, DXEPINT_SETUP | DXEPINT_XFERCOMPL);
    mmio_write32(DAINTMSK, DAINT_IN(0) | DAINT_OUT(0));
    usb_bulk_mps = 512;
    usb_ep0_arm_out();

    mmio_write32(GAHBCFG, GAHBCFG_GLBL_INTR_EN);
    mmio_write32(IRQ_ENABLE_1, IRQ_USB);
    usb_ready = true;
    uart_add_tx_mirror(usb_putc, usb_flush);
    delay_us(3000);
    mmio_write32(DCTL, mmio_read32(DCTL) & ~DCTL_SFTDISCON);   // つなぐ（ホストが列挙を始める）
    return true;
}

void usb_disconnect(void)
{
    if (!usb_ready)
        return;
    usb_flush();    // 送っている途中の分を送り終えてから、ホストから切り離す
    mmio_write32(DCTL, mmio_read32(DCTL) | DCTL_SFTDISCON);
}

void usb_status(void)
{
    if (!usb_ready) {
        printf("usb: not initialized\n");
        return;
    }
    uint32_t dsts = mmio_read32(DSTS);
    printf("usb: %s, %s, address %u, DTR %d, tx dropped %llu\n",
           usb_configured ? "configured" : "not configured (no host?)",
           !usb_configured ? "-" : DSTS_ENUMSPD(dsts) == DSTS_ENUMSPD_HS ? "high speed" : "full speed",
           (unsigned)((mmio_read32(DCFG) & DCFG_DEVADDR_MASK) >> 4), usb_dtr,
           (unsigned long long)usb_tx_dropped);
    printf("  ethernet (CDC-ECM): %s, rx %llu frames (dropped %llu), tx %llu frames (dropped %llu)\n",
           usb_eth_on ? "up" : "down", (unsigned long long)usb_eth_rx_frames,
           (unsigned long long)usb_eth_rx_dropped, (unsigned long long)usb_eth_tx_frames,
           (unsigned long long)usb_eth_tx_dropped);
    printf("  GINTSTS %08x GOTGCTL %08x DCTL %08x DSTS %08x\n", (unsigned)mmio_read32(GINTSTS),
           (unsigned)mmio_read32(GOTGCTL), (unsigned)mmio_read32(DCTL), (unsigned)dsts);
    // シリアルの送信（バルク IN）: 送信中か、止まりの印、送信バッファに残っている量、エンドポイントのレジスタ
    printf("  serial tx: busy %d stalled %d queued %u, DIEPCTL %08x DIEPTSIZ %08x DTXFSTS %08x\n", usb_tx_busy,
           usb_tx_stalled, (unsigned)((usb_tx_head - usb_tx_tail) % TX_BUF_SIZE), (unsigned)mmio_read32(DIEPCTL(EP_TX)),
           (unsigned)mmio_read32(DIEPTSIZ(EP_TX)), (unsigned)mmio_read32(DTXFSTS(EP_TX)));
}
