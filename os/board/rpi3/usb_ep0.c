// USB のエンドポイント 0（制御転送）: 記述子、標準の要求とクラスの要求、エンドポイントの使い始め

#include <string.h>
#include "../../kernel/klog.h"
#include "usb.h"
#include "mmio.h"
#include "usb_int.h"

#define DXEPCTL_STALL           (1U << 21)
#define DXEPCTL_EPTYPE_INTR     (3U << 18)
#define DOEPTSIZ0_SUPCNT(x)     ((x) << 29)
#define EP_NOTIFY       3
#define EP0_MPS         64
#define IF_ETH_DATA     3

// 記述子（USB 2.0 9.6 節、CDC 1.2 5.2.3 節、PSTN 1.2 5.3 節）
static const uint8_t device_desc[18] = {
    18, 1, 0x00, 0x02,      // bLength, DEVICE, bcdUSB 2.00
    0xEF, 0x02, 0x01,       // 複合機器（IAD を使う。Miscellaneous / Common Class / IAD）
    EP0_MPS,
    0x6B, 0x1D, 0x04, 0x01, // 1d6b:0104（Linux の g_multi「Multifunction Composite Gadget」と同じ。legacy/multi.c）
    0x00, 0x01,             // bcdDevice 1.00
    1, 2, 0,                // 文字列: 製造者、製品、シリアル番号なし
    1,                      // 構成の数
};

static const uint8_t qualifier_desc[10] = { 10, 6, 0x00, 0x02, 0xEF, 0x02, 0x01, EP0_MPS, 1, 0 };

// 文字列 3 は ECM の iMACAddress（ホスト側のインターフェースの MAC アドレス。12 桁の 16 進）
static const char *const strings[] = { nullptr, "Monocs", "Monocs console", USB_ETH_HOST_MAC_STR };

// 構成の記述子（最大パケット長が速さで変わるので、要求のたびに作る）
static uint8_t config_desc[192];

static uint32_t build_config(uint32_t mps)
{
    uint8_t *p = config_desc;
#define B(...) do { const uint8_t b_[] = { __VA_ARGS__ }; memcpy(p, b_, sizeof(b_)); p += sizeof(b_); } while (0)
    B(9, 2, 0, 0, 4, 1, 0, 0x80, 250);      // 構成: インターフェース 4 個、バスから給電、500mA（長さは後で）
    // ACM（インターフェース 0・1）
    B(8, 0x0B, 0, 2, 0x02, 0x02, 0x00, 0);  // IAD
    // インターフェース 0: 通信クラス（CDC 2）、ACM（2）、プロトコルなし（0。AT コマンドで探られないように）
    B(9, 4, 0, 0, 1, 0x02, 0x02, 0x00, 0);
    B(5, 0x24, 0x00, 0x10, 0x01);           // Header（CDC 1.10）
    B(5, 0x24, 0x01, 0x00, 0x01);           // Call Management（データインターフェース 1）
    B(4, 0x24, 0x02, 0x02);                 // ACM: Set/Get_Line_Coding、Set_Control_Line_State
    B(5, 0x24, 0x06, 0x00, 0x01);           // Union（制御 0、データ 1）
    B(7, 5, 0x80 | EP_NOTIFY, 0x03, 16, 0, 16);   // 割り込み IN、16 バイト
    B(9, 4, 1, 0, 2, 0x0A, 0x00, 0x00, 0);  // インターフェース 1: データクラス（0x0A）
    B(7, 5, 0x80 | EP_TX, 0x02, mps & 0xFF, mps >> 8, 0);  // バルク IN
    B(7, 5, EP_RX, 0x02, mps & 0xFF, mps >> 8, 0);         // バルク OUT
    // ECM（インターフェース 2・3）
    B(8, 0x0B, IF_ETH_COMM, 2, 0x02, 0x06, 0x00, 0);       // IAD
    B(9, 4, IF_ETH_COMM, 0, 1, 0x02, 0x06, 0x00, 0);       // 通信クラス、ECM（6）
    B(5, 0x24, 0x00, 0x10, 0x01);                           // Header
    B(5, 0x24, 0x06, IF_ETH_COMM, IF_ETH_DATA);             // Union
    B(13, 0x24, 0x0F, 3, 0, 0, 0, 0,                        // Ethernet Networking（MAC は文字列 3、統計なし、
      ETH_FRAME_MAX & 0xFF, ETH_FRAME_MAX >> 8, 0, 0, 0);   //   最大 1514 バイト、マルチキャストのフィルターなし）
    B(7, 5, 0x80 | EP_ETH_NOTIFY, 0x03, 16, 0, 9);          // 割り込み IN、16 バイト、2^(9-1) マイクロフレーム
    B(9, 4, IF_ETH_DATA, 0, 0, 0x0A, 0x00, 0x00, 0);        // データ: 代替設定 0（エンドポイントなし = 止める）
    B(9, 4, IF_ETH_DATA, 1, 2, 0x0A, 0x00, 0x00, 0);        // データ: 代替設定 1（使う）
    B(7, 5, 0x80 | EP_ETH, 0x02, mps & 0xFF, mps >> 8, 0);
    B(7, 5, EP_ETH, 0x02, mps & 0xFF, mps >> 8, 0);
#undef B
    uint32_t len = (uint32_t)(p - config_desc);
    config_desc[2] = (uint8_t)len;
    config_desc[3] = (uint8_t)(len >> 8);
    return len;
}

uint8_t usb_setup_pkt[8];
uint8_t usb_ep0_buf[64];
uint32_t usb_ep0_out_len;
static bool ep0_wait_coding;    // 制御転送の OUT のデータ（SET_LINE_CODING）を待っている
static bool ep0_discard;    // 制御転送の OUT のデータを受け取って捨てる（使わないクラスのリクエスト）

// 制御転送の IN のデータ（64 バイトのパケットに分けて送る）
static uint8_t ep0_tx_buf[256];
static uint32_t ep0_tx_pos, ep0_tx_len;
static bool ep0_tx_zlp;         // 最後に長さ 0 のパケットを送る
static uint8_t line_coding[7] = { 0x00, 0xC6, 0x2D, 0x00, 0, 0, 8 };  // 3000000bps、1 ストップ、パリティなし、8 ビット

// ---- エンドポイント 0（制御転送） ----

void usb_ep0_arm_out(void)
{
    mmio_write32(DOEPTSIZ(0), DOEPTSIZ0_SUPCNT(3) | DXEPTSIZ_PKTCNT(1) | EP0_MPS);
    mmio_write32(DOEPCTL(0), DXEPCTL_EPENA | DXEPCTL_CNAK);
}

// 次のパケット（64 バイトまで）を送る
static void ep0_send_chunk(void)
{
    uint32_t n = ep0_tx_len - ep0_tx_pos;
    if (n > EP0_MPS)
        n = EP0_MPS;
    mmio_write32(DIEPTSIZ(0), DXEPTSIZ_PKTCNT(1) | n);
    mmio_write32(DIEPCTL(0), DXEPCTL_EPENA | DXEPCTL_CNAK);
    usb_fifo_write(0, ep0_tx_buf + ep0_tx_pos, n);
    ep0_tx_pos += n;
}

// IN のデータ。ホストが求めた長さ（wLength）より短く、64 の倍数なら、最後に長さ 0 のパケットで終わりを示す
// （USB 2.0 8.5.3.2）。len が 0 なら状態のステージの長さ 0 のパケット
static void ep0_reply(const void *data, uint32_t len, uint32_t wlength)
{
    if (len > wlength && wlength)
        len = wlength;
    if (len > sizeof(ep0_tx_buf))
        len = sizeof(ep0_tx_buf);
    if (len)
        memcpy(ep0_tx_buf, data, len);
    ep0_tx_len = len;
    ep0_tx_pos = 0;
    ep0_tx_zlp = len && len < wlength && len % EP0_MPS == 0;
    ep0_send_chunk();
}

static void ep0_send(const void *data, uint32_t len)
{
    ep0_reply(data, len, len);
}

// IN の 1 パケットを送り終えた
void usb_ep0_in_done(void)
{
    if (ep0_tx_pos < ep0_tx_len) {
        ep0_send_chunk();
    } else if (ep0_tx_zlp) {
        ep0_tx_zlp = false;
        ep0_send_chunk();   // 長さ 0
    }
}

static void ep0_stall(void)
{
    mmio_write32(DIEPCTL(0), mmio_read32(DIEPCTL(0)) | DXEPCTL_STALL);
    mmio_write32(DOEPCTL(0), mmio_read32(DOEPCTL(0)) | DXEPCTL_STALL);
}

static void send_string(int index, uint32_t max)
{
    uint8_t buf[64];
    uint32_t len;
    if (index == 0) {
        buf[2] = 0x09;      // 英語（米国）0x0409
        buf[3] = 0x04;
        len = 4;
    } else if (index < (int)(sizeof(strings) / sizeof(strings[0]))) {
        const char *s = strings[index];
        len = 2;
        for (; *s && len + 2 <= sizeof(buf); s++) {
            buf[len++] = (uint8_t)*s;   // UTF-16LE（ASCII だけ）
            buf[len++] = 0;
        }
    } else {
        ep0_stall();
        return;
    }
    buf[0] = (uint8_t)len;
    buf[1] = 3;
    ep0_reply(buf, len, max);
}

static void activate_endpoints(void)
{
    // バルク IN（送信）
    mmio_write32(DIEPCTL(EP_TX), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_BULK | DXEPCTL_TXFNUM(1) |
                                 DXEPCTL_SETD0PID | DXEPCTL_SNAK | usb_bulk_mps);
    // 割り込み IN（通知。送らない）
    mmio_write32(DIEPCTL(EP_NOTIFY), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_INTR | DXEPCTL_TXFNUM(2) |
                                     DXEPCTL_SETD0PID | DXEPCTL_SNAK | 16);
    // バルク OUT（受信）
    mmio_write32(DOEPCTL(EP_RX), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_BULK | DXEPCTL_SETD0PID | usb_bulk_mps);
    mmio_write32(DOEPTSIZ(EP_RX), DXEPTSIZ_PKTCNT(1) | usb_bulk_mps);
    usb_ep_start(DOEPCTL(EP_RX));
    // ECM の通知（割り込み IN）。データのエンドポイントは代替設定 1 にされたとき（usb_eth_set_alt）
    mmio_write32(DIEPCTL(EP_ETH_NOTIFY), DXEPCTL_USBACTEP | DXEPCTL_EPTYPE_INTR | DXEPCTL_TXFNUM(4) |
                                         DXEPCTL_SETD0PID | DXEPCTL_SNAK | 16);
    mmio_write32(DAINTMSK, DAINT_IN(0) | DAINT_OUT(0) | DAINT_IN(EP_TX) | DAINT_OUT(EP_RX) |
                               DAINT_IN(EP_ETH) | DAINT_OUT(EP_ETH));
}

// GET_DESCRIPTOR: value の上の 8 ビットが種類、下が番号。max はホストが求めた長さ
static void send_descriptor(uint16_t value, uint32_t max)
{
    switch (value >> 8) {
    case 1:
        ep0_reply(device_desc, sizeof(device_desc), max);
        return;
    case 2:
        ep0_reply(config_desc, build_config(usb_bulk_mps), max);
        return;
    case 3:
        send_string(value & 0xFF, max);
        return;
    case 6:
        ep0_reply(qualifier_desc, sizeof(qualifier_desc), max);
        return;
    default:
        ep0_stall();
        return;
    }
}

static void set_configuration(uint16_t value)
{
    if ((value == 1) != usb_configured)
        klog_printf("usb: %s by the host", value == 1 ? "configured" : "unconfigured");
    usb_configured = value == 1;
    if (usb_configured)
        activate_endpoints();
    usb_tx_busy = false;
    usb_eth_set_alt(0);
}

// ホストが端末を開いた・閉じた
static void set_dtr(bool on)
{
    usb_dtr = on;
    if (on) {
        usb_start_tx();
    } else {        // 送っていない分と、コントローラに渡した送信の残りを捨てる
        usb_tx_head = usb_tx_tail = 0;
        usb_abort_tx();
    }
}

static void handle_setup(void)
{
    uint8_t type = usb_setup_pkt[0], req = usb_setup_pkt[1];
    uint16_t value = usb_setup_pkt[2] | usb_setup_pkt[3] << 8;
    uint16_t index = usb_setup_pkt[4] | usb_setup_pkt[5] << 8;
    uint16_t length = usb_setup_pkt[6] | usb_setup_pkt[7] << 8;

    ep0_wait_coding = false;
    ep0_discard = false;
    switch (type << 8 | req) {
    case 0x8006: // GET_DESCRIPTOR
        send_descriptor(value, length);
        return;
    case 0x0005: // SET_ADDRESS（状態のステージより前に設定してよい。コントローラが扱う）
        mmio_write32(DCFG, (mmio_read32(DCFG) & ~DCFG_DEVADDR_MASK) | (uint32_t)(value & 0x7F) << 4);
        ep0_send(nullptr, 0);
        return;
    case 0x0009: // SET_CONFIGURATION
        set_configuration(value);
        ep0_send(nullptr, 0);
        return;
    case 0x8008: { // GET_CONFIGURATION
        uint8_t c = usb_configured;
        ep0_send(&c, 1);
        return;
    }
    case 0x8000: case 0x8100: case 0x8200: { // GET_STATUS
        uint8_t s[2] = { 0, 0 };
        ep0_send(s, length < 2 ? length : 2);
        return;
    }
    case 0x810A: { // GET_INTERFACE
        uint8_t a = (index == IF_ETH_DATA && usb_eth_on) ? 1 : 0;
        ep0_send(&a, 1);
        return;
    }
    case 0x010B: // SET_INTERFACE
        if (index == IF_ETH_DATA)
            usb_eth_set_alt(value);
        ep0_send(nullptr, 0);
        return;
    case 0x0001: case 0x0101: case 0x0201: // CLEAR_FEATURE
    case 0x0003: case 0x0103: case 0x0203: // SET_FEATURE
        ep0_send(nullptr, 0);
        return;
    case 0x2120: // SET_LINE_CODING（OUT のデータ 7 バイトを待つ）
        ep0_wait_coding = true;
        return;
    case 0xA121: // GET_LINE_CODING
        ep0_send(line_coding, length < 7 ? length : 7);
        return;
    case 0x2122: // SET_CONTROL_LINE_STATE
        set_dtr(value & 1);
        ep0_send(nullptr, 0);
        return;
    case 0x2123: // SEND_BREAK
    case 0x2143: // SET_ETHERNET_PACKET_FILTER（ECM 6.2.4。フィルターはしない）
        if (length) {
            ep0_discard = true;
            return;
        }
        ep0_send(nullptr, 0);
        return;
    default:
        if ((type & 0x60) == 0x20 && !(type & 0x80) && length) {
            // そのほかのクラスのリクエスト（OUT のデータあり）: 受け取って捨てる
            ep0_discard = true;
            return;
        }
        ep0_stall();
        return;
    }
}

// 制御転送の OUT が終わった（要求の 8 バイトか、そのデータ）。i は割り込みの要因
void usb_ep0_out_done(uint32_t i)
{
    if (i & DXEPINT_SETUP) {
        handle_setup();
    } else if ((i & DXEPINT_XFERCOMPL) && ep0_wait_coding) {
        // SET_LINE_CODING のデータ。状態のステージ（長さ 0 の IN）を返す
        if (usb_ep0_out_len >= 7)
            memcpy(line_coding, usb_ep0_buf, 7);
        ep0_wait_coding = false;
        ep0_send(nullptr, 0);
    } else if ((i & DXEPINT_XFERCOMPL) && ep0_discard) {
        ep0_discard = false;
        ep0_send(nullptr, 0);
    }
    usb_ep0_arm_out();
}
