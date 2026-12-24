// Wi-Fi のスキャン（escan）: 始める、届いた結果を一覧にする

#include <string.h>
#include "wifi.h"
#include "le.h"
#include "timer.h"
#include "wifi_int.h"

#define ESCAN_STATUS_PARTIAL    8       // 結果の途中（ほかの値なら終わり）
#define BSS_INFO_MIN            128     // brcmf_bss_info_le の、使うところまでの長さ
#define ESCAN_RESULT_HDR        12      // brcmf_escan_result_le の頭（長さ、版、sync_id、数）

static struct wifi_bss bss_list[WIFI_MAX_BSS];
static int bss_count;
static bool scan_done;

// 見つけたアクセスポイント 1 つ（brcmf_bss_info_le。b は blen バイト）を一覧に入れる。同じものは強いほうを残す
static void add_bss(const uint8_t *b, uint32_t blen)
{
    if (blen < BSS_INFO_MIN)
        return;
    struct wifi_bss x = {0};
    memcpy(x.bssid, b + 8, 6);
    uint32_t sl = b[18] > 32 ? 32 : b[18];
    memcpy(x.ssid, b + 19, sl);
    x.ssid[sl] = 0;
    uint32_t cap = le16_get(b + 16);
    uint16_t chanspec = (uint16_t)le16_get(b + 72);
    x.rssi = (int16_t)le16_get(b + 78);
    x.channel = b[81] ? b[88] : (chanspec & 0xFF);
    x.chanspec = chanspec;
    uint32_t ie_off = le16_get(b + 116), ie_len = le32_get(b + 120);
    x.privacy = (cap & 0x10) != 0;
    // 情報要素: RSN（48）は WPA2、ベンダー固有（221）の 00:50:F2:01 は WPA
    if (ie_off <= blen && ie_len <= blen - ie_off) {
        const uint8_t *ie = b + ie_off, *end = ie + ie_len;
        while (ie + 2 <= end && ie + 2 + ie[1] <= end) {
            if (ie[0] == 48)
                x.wpa2 = true;
            if (ie[0] == 221 && ie[1] >= 4 && ie[2] == 0x00 && ie[3] == 0x50 && ie[4] == 0xF2 && ie[5] == 1)
                x.wpa = true;
            ie += 2 + ie[1];
        }
    }
    for (int i = 0; i < bss_count; i++)
        if (!memcmp(bss_list[i].bssid, x.bssid, 6)) {
            if (x.rssi > bss_list[i].rssi)
                bss_list[i] = x;
            return;
        }
    if (bss_count < WIFI_MAX_BSS)
        bss_list[bss_count++] = x;
}

// スキャンの結果のイベント（E_ESCAN_RESULT）の中身: 頭に続けて、見つけたものが 1 つか、いくつか並ぶ
void wifi_scan_event(uint32_t status, const uint8_t *data, uint32_t len)
{
    if (status != ESCAN_STATUS_PARTIAL) {
        scan_done = true;
        return;
    }
    if (len < ESCAN_RESULT_HDR + BSS_INFO_MIN)
        return;
    uint32_t n = le16_get(data + 10);
    const uint8_t *b = data + ESCAN_RESULT_HDR, *end = data + len;
    for (uint32_t i = 0; i < n && b + 8 <= end; i++) {
        uint32_t bl = le32_get(b + 4);
        if (bl < BSS_INFO_MIN || b + bl > end)
            break;
        add_bss(b, bl);
        b += bl;
    }
}

void wifi_poll(void)
{
    if (!wifi_chip_info.running)
        return;
    wifi_bus_lock();
    wifi_poll_rx();
    wifi_bus_unlock();
}

// 周りのアクセスポイントを探す（escan。結果は E_ESCAN_RESULT で届く）。見つけた数。負は誤り
// 始めるだけ（待たない）。終わったかは wifi_scan_poll で
int wifi_scan_begin(void)
{
    if (!wifi_chip_info.running)
        return -1;
    bss_count = 0;
    scan_done = false;
    static uint8_t p[76];
    memset(p, 0, sizeof p);
    le32_put(p, 1);             // version
    le16_put(p + 4, 1);         // action = start
    le16_put(p + 6, 0x1234);    // sync_id
    memset(p + 44, 0xFF, 6);    // bssid = すべて
    p[50] = 2;                  // bss_type = any
    p[51] = 0;                  // scan_type = 能動（既定）
    le32_put(p + 52, 0xFFFFFFFFU); // nprobes = 既定
    le32_put(p + 56, 0xFFFFFFFFU);
    le32_put(p + 60, 0xFFFFFFFFU);
    le32_put(p + 64, 0xFFFFFFFFU);
    le32_put(p + 68, 0);        // すべてのチャンネル
    int r = wifi_iovar_set("escan", p, sizeof p);
    return r > 0 ? -r : r;
}

// 終わっていれば見つけた数（list に一覧）、まだなら -1。結果はタイマー割り込み（wifi_net_poll）か wifi_poll が読む
int wifi_scan_poll(const struct wifi_bss **list)
{
    *list = bss_list;
    return scan_done ? bss_count : -1;
}

int wifi_scan(const struct wifi_bss **list, uint32_t timeout_ms)
{
    int r = wifi_scan_begin();
    if (r)
        return r;
    uint64_t end = timer_now_us() + (uint64_t)timeout_ms * 1000;
    while (!scan_done && timer_now_us() < end) {
        wifi_poll();
        timer_delay_us(1000);
    }
    *list = bss_list;
    if (!scan_done)
        return -10;
    return bss_count;
}
