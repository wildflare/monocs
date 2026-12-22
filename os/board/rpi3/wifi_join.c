// Wi-Fi のイベント・スキャン・接続（ファームウェアの中の WPA2 の認証 sup_wpa を使う）

#include <string.h>
#include "wifi.h"
#include "timer.h"
#include "wifi_int.h"

// ---- イベント（チャンネル 1。BCDC の頭、Ethernet の頭（型 0x886C）、Broadcom の頭、イベントの本体。fweh.h）----
#define ETHERTYPE_BRCM          0x886C
#define EVENT_MSG_LEN           48
#define E_DEAUTH                5
#define E_DEAUTH_IND            6
#define E_DISASSOC              11
#define E_DISASSOC_IND          12
#define WLC_SUP_KEYED           6
struct join_state {
    bool set_ssid_done, link, psk_done, keyed;
    uint32_t set_ssid_status;
};

static struct join_state join;

// 接続の間に届いたイベントの記録（うまくいかないときに `wifi connect` が表示する）
static struct wifi_event_rec join_trace[WIFI_TRACE_MAX];
static int join_trace_count;
#define ESCAN_STATUS_PARTIAL    8

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

static struct wifi_bss bss_list[WIFI_MAX_BSS];
static int bss_count;
static bool scan_done;

static void add_bss(const uint8_t *b, uint32_t blen)
{
    if (blen < 128)
        return;
    struct wifi_bss x = {0};
    memcpy(x.bssid, b + 8, 6);
    uint32_t sl = b[18] > 32 ? 32 : b[18];
    memcpy(x.ssid, b + 19, sl);
    x.ssid[sl] = 0;
    uint16_t cap = b[16] | (b[17] << 8);
    uint16_t chanspec = b[72] | (b[73] << 8);
    x.rssi = (int16_t)(b[78] | (b[79] << 8));
    x.channel = b[81] ? b[88] : (chanspec & 0xFF);
    x.chanspec = chanspec;
    uint32_t ie_off = b[116] | (b[117] << 8), ie_len = wifi_le32(b + 120);
    x.privacy = (cap & 0x10) != 0;
    // 情報要素: RSN（48）は WPA2、ベンダー固有（221）の 00:50:F2:01 は WPA
    if (ie_off + ie_len <= blen) {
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

void wifi_handle_event(const uint8_t *d, uint32_t len)
{
    if (len < BCDC_HEADER_LEN)
        return;
    uint32_t off = BCDC_HEADER_LEN + d[3] * 4;
    if (len < off + 14 + 10 + EVENT_MSG_LEN)
        return;
    const uint8_t *eth = d + off;
    if (((eth[12] << 8) | eth[13]) != ETHERTYPE_BRCM)
        return;
    const uint8_t *m = eth + 24;
    uint32_t type = be32(m + 4), status = be32(m + 8), reason = be32(m + 12), dlen = be32(m + 20);
    const uint8_t *data = m + EVENT_MSG_LEN;
    if (data + dlen > d + len)
        dlen = (uint32_t)(d + len - data);
    wifi_chip_info.last_event = type;
    if (type < WIFI_EVENT_TYPES)
        wifi_chip_info.event_counts[type]++;
    uint32_t eflags = (m[2] << 8) | m[3];
    if (type != E_ESCAN_RESULT && join_trace_count < WIFI_TRACE_MAX)
        join_trace[join_trace_count++] = (struct wifi_event_rec){type, status, reason, eflags};
    switch (type) {
    case E_SET_SSID:
        join.set_ssid_done = true;
        join.set_ssid_status = status;
        break;
    case E_LINK:
        join.link = (eflags & 1) != 0;
        if (!join.link)
            join.keyed = false;
        break;
    case E_PSK_SUP:
        join.psk_done = true;
        join.keyed = status == WLC_SUP_KEYED;
        break;
    case E_DEAUTH:
    case E_DEAUTH_IND:
    case E_DISASSOC:
    case E_DISASSOC_IND:
        join.link = false;
        join.keyed = false;
        break;
    }
    if (type == E_ESCAN_RESULT) {
        if (status == ESCAN_STATUS_PARTIAL && dlen >= 12 + 128) {
            uint32_t n = data[10] | (data[11] << 8);
            const uint8_t *b = data + 12;
            for (uint32_t i = 0; i < n && b + 8 <= data + dlen; i++) {
                uint32_t bl = wifi_le32(b + 4);
                if (bl < 128 || b + bl > data + dlen)
                    break;
                add_bss(b, bl);
                b += bl;
            }
        } else if (status != ESCAN_STATUS_PARTIAL) {
            scan_done = true;
        }
    }
}

static void wifi_poll(void)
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
    wifi_put32(p, 1);                // version
    p[4] = 1;                   // action = start
    p[6] = 0x34;                // sync_id
    p[6 + 1] = 0x12;
    memset(p + 44, 0xFF, 6);    // bssid = すべて
    p[50] = 2;                  // bss_type = any
    p[51] = 0;                  // scan_type = 能動（既定）
    wifi_put32(p + 52, 0xFFFFFFFFU); // nprobes = 既定
    wifi_put32(p + 56, 0xFFFFFFFFU);
    wifi_put32(p + 60, 0xFFFFFFFFU);
    wifi_put32(p + 64, 0xFFFFFFFFU);
    wifi_put32(p + 68, 0);           // すべてのチャンネル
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

// ---- 接続（ファームウェアの中の WPA2 の認証 sup_wpa を使う。cfg80211.c の brcmf_cfg80211_connect と同じ設定）----
#define WLC_SET_INFRA           20
#define WLC_SET_AUTH            22
#define WLC_SET_SSID            26
#define WLC_DISASSOC            52
#define WLC_SET_WSEC_PMK        268
#define TKIP_ENABLED            0x0002
#define AES_ENABLED             0x0004
#define WPA_AUTH_DISABLED       0x0000
#define WPA_AUTH_PSK            0x0004
#define WPA2_AUTH_PSK           0x0080
#define WSEC_PASSPHRASE         1
#define WSEC_PMK_KEYLEN         128     // brcmf_wsec_pmk_le の key（BRCMF_WSEC_MAX_SAE_PASSWORD_LEN）

static int set_int(const char *name, uint32_t v)
{
    return wifi_iovar_set(name, &v, 4);
}

static int ioctl_int(uint32_t cmd, uint32_t v)
{
    return wifi_ioctl(cmd, true, &v, 4);
}

static bool hexkey(const char *s, uint8_t out[32])
{
    for (int i = 0; i < 64; i++) {
        char c = s[i];
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0)
            return false;
        if (i % 2 == 0)
            out[i / 2] = (uint8_t)(v << 4);
        else
            out[i / 2] |= (uint8_t)v;
    }
    return s[64] == 0;
}

// pass が空なら暗号なし。8〜63 文字ならパスフレーズ、16 進の 64 文字なら PSK そのもの（wpa_supplicant.conf と同じ）
// 始めるだけ（待たない）。結果は wifi_connect_poll で
static struct {
    bool active, secured;
    uint64_t end;
    char ssid[33];
} joining;

int wifi_connect_begin(const char *ssid, const char *pass, int security, const struct wifi_bss *hint, uint32_t timeout_ms)
{
    if (!wifi_chip_info.running)
        return WIFI_ERR_NOT_RUNNING;
    size_t sl = strlen(ssid), pl = pass ? strlen(pass) : 0;
    if (sl == 0 || sl > 32)
        return WIFI_ERR_BAD_SSID;
    uint8_t pmk_raw[32];
    bool raw = pl == 64 && hexkey(pass, pmk_raw);
    if (pl && !raw && (pl < 8 || pl > 63))
        return WIFI_ERR_BAD_PASS;

    joining.active = false;
    wifi_chip_info.connected = false;
    wifi_ioctl(WLC_DISASSOC, true, nullptr, 0);
    memset(&join, 0, sizeof join);
    join_trace_count = 0;
    // brcmf_cfg80211_connect と同じく、WPA2 なら WPA2 の PSK と AES だけ、WPA なら WPA の PSK と TKIP・AES
    uint32_t wsec = !pl ? 0 : security == WIFI_SEC_WPA ? TKIP_ENABLED | AES_ENABLED : AES_ENABLED;
    uint32_t wpa_auth = !pl ? WPA_AUTH_DISABLED : security == WIFI_SEC_WPA ? WPA_AUTH_PSK : WPA2_AUTH_PSK;
    int r = ioctl_int(WLC_SET_INFRA, 1);
    if (!r) r = ioctl_int(WLC_SET_AUTH, 0);                         // オープンシステム認証
    if (!r) r = set_int("wsec", wsec);
    if (!r) r = set_int("wpa_auth", wpa_auth);
    if (!r) r = set_int("sup_wpa", pl ? 1 : 0);
    if (!r && pl) {
        static uint8_t pmk[4 + WSEC_PMK_KEYLEN];
        memset(pmk, 0, sizeof pmk);
        uint16_t klen = raw ? 32 : (uint16_t)pl, flags = raw ? 0 : WSEC_PASSPHRASE;
        pmk[0] = (uint8_t)klen;
        pmk[1] = (uint8_t)(klen >> 8);
        pmk[2] = (uint8_t)flags;
        pmk[3] = (uint8_t)(flags >> 8);
        memcpy(pmk + 4, raw ? pmk_raw : (const uint8_t *)pass, klen);
        r = wifi_ioctl(WLC_SET_WSEC_PMK, true, pmk, sizeof pmk);
        memset(pmk, 0, sizeof pmk);
    }
    if (r)
        return WIFI_ERR_SETUP;
    // Linux の brcmfmac（cfg80211.c の brcmf_cfg80211_connect）と同じ struct brcmf_join_params: SSID（長さ u32 と
    // 32 バイト）に続けて、スキャンでわかっている相手の BSSID とチャンネル（assoc_params: bssid[6]・詰め物 2・
    // chanspec_num u32・chanspec_list u16）。渡すとファームウェアが自分でスキャンし直さない（2026-11-17。SSID だけの
    // ときは、つなぐのに 2.8 秒かかっていた）。hint がなければ SSID だけ（今までどおり）
    uint8_t jp[52] = {0};
    wifi_put32(jp, (uint32_t)sl);
    memcpy(jp + 4, ssid, sl);
    size_t jlen = 36;
    if (hint && hint->chanspec) {
        memcpy(jp + 36, hint->bssid, 6);
        wifi_put32(jp + 44, 1);
        jp[48] = (uint8_t)hint->chanspec;
        jp[49] = (uint8_t)(hint->chanspec >> 8);
        jlen = 50;
    }
    if (wifi_ioctl(WLC_SET_SSID, true, jp, jlen))
        return WIFI_ERR_SETUP;
    memcpy(joining.ssid, ssid, sl);
    joining.ssid[sl] = 0;
    joining.secured = pl != 0;
    joining.end = timer_now_us() + (uint64_t)timeout_ms * 1000;
    joining.active = true;
    return 0;
}

// 0 = つながった、WIFI_PENDING = まだ、負 = WIFI_ERR_*。イベントはタイマー割り込み（wifi_net_poll）か wifi_poll が読む
int wifi_connect_poll(void)
{
    if (!joining.active)
        return wifi_chip_info.connected ? 0 : WIFI_ERR_NOT_RUNNING;
    int r = WIFI_PENDING;
    if (join.set_ssid_done && join.set_ssid_status != 0)
        r = WIFI_ERR_JOIN - (int)join.set_ssid_status;      // 1: 失敗、2: 時間切れ、3: 見つからない
    else if (join.psk_done && !join.keyed)
        r = WIFI_ERR_AUTH;                                  // パスワードが違うなど
    else if (join.link && (!joining.secured || join.keyed)) {
        strcpy(wifi_chip_info.ssid, joining.ssid);
        wifi_chip_info.connected = true;
        r = 0;
    } else if (timer_now_us() >= joining.end)
        r = WIFI_ERR_TIMEOUT;
    if (r != WIFI_PENDING)
        joining.active = false;
    return r;
}

int wifi_connect(const char *ssid, const char *pass, int security, const struct wifi_bss *hint, uint32_t timeout_ms)
{
    int r = wifi_connect_begin(ssid, pass, security, hint, timeout_ms);
    if (r)
        return r;
    while ((r = wifi_connect_poll()) == WIFI_PENDING) {
        wifi_poll();
        timer_delay_us(1000);
    }
    return r;
}

int wifi_join_trace(const struct wifi_event_rec **list)
{
    *list = join_trace;
    return join_trace_count;
}

void wifi_disconnect(void)
{
    joining.active = false;
    wifi_ioctl(WLC_DISASSOC, true, nullptr, 0);
    wifi_chip_info.connected = false;
}

bool wifi_link_up(void)
{
    if (wifi_chip_info.connected && !join.link)
        wifi_chip_info.connected = false;     // 切れた（DEAUTH・DISASSOC・LINK のイベント）
    return wifi_chip_info.connected;
}

int wifi_rssi(void)
{
    int32_t v = 0;
    return wifi_ioctl(127 /* WLC_GET_RSSI */, false, &v, 4) == 0 ? v : 0;
}
