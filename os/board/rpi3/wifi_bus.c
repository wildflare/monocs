// Wi-Fi のバス: SDIO のロック、SDPCM の枠の送り受け、BCDC の制御のコマンド（dcmd・iovar）

#include <string.h>
#include "wifi.h"
#include "sdio.h"
#include "timer.h"
#include "wifi_int.h"

// ---- SDPCM（機能 2 の上の枠）と BCDC（制御のコマンド）。sdio.c・bcdc.c と同じ形 ----
// 枠: ハードの頭（長さ、長さの反転。各 16 ビット）、ソフトの頭（番号 8・チャンネル 4・次の長さ 8・データの位置 8、
// 流れの制御 8・送ってよい番号の上限 8）、データ。チャンネル 0 = 制御、1 = イベント、2 = データ
#define SDPCM_HDRLEN            12
#define SDPCM_CONTROL_CHANNEL   0
#define SDPCM_EVENT_CHANNEL     1
#define SDPCM_GLOM_CHANNEL      3       // まとめた枠（superframe）の案内
#define FIRSTREAD               64
#define MAX_FRAME               2048
#define SD_TOSBMAILBOX          0x40
#define SD_TOHOSTMAILBOXDATA    0x4C
#define I_HMB_FRAME_IND         (1U << 6)
#define I_HMB_HOST_INT          (1U << 7)
#define SMB_INT_ACK             (1U << 1)
#define F2_ADDR                 (SBSDIO_SB_ACCESS_2_4B_FLAG)   // 機能 2 の FIFO（brcmfmac は ChipCommon の窓で）
#define BCDC_DCMD_ERROR         0x01
#define BCDC_DCMD_SET           0x02
#define BCDC_DCMD_ID_SHIFT      16
#define BCDC_DCMD_LEN           16
#define WLC_GET_VAR             262
#define WLC_SET_VAR             263
// ---- バスのロック: SDIO（EMMC）を使うのは 1 か所ずつ。シェルなどは待って取る（同じコアなら重ねて取れる）。
// タイマー割り込み（wifi_net_poll）と lwIP の送信（wifi_send_eth）は、空いているときだけ使う（待たない）
// 受信を割り込みで読むとき（wifi_chip_info.irq_mode）: バスを持っている間は、コントローラに割り込みを上げさせない
// （自分の読み書きの最中に上がっても読めない）。外すときに、チップが上げていれば読んでから、また上げさせる。
// 割り込み（wifi_handle_irq、コア 0）は、バスが空いていれば読み、空いていなければ上げさせないようにして戻る
// （持っているところが外すときに読む）。行き違いで上げさせないまま空いても、10ms ごとのタイマーが拾う。
atomic_int wifi_bus_owner = -1;
int wifi_bus_depth;
static int ioctl_locked(uint32_t cmd, bool set, void *buf, uint32_t len);

static void bus_taken(void)
{
    wifi_bus_depth = 1;
    if (wifi_chip_info.irq_mode)
        sdio_card_irq_signal(false);
}

void wifi_bus_lock(void)
{
    int me = cpu_id();
    if (atomic_load_explicit(&wifi_bus_owner, memory_order_relaxed) == me) {
        wifi_bus_depth++;
        return;
    }
    int expected = -1;
    while (!atomic_compare_exchange_weak_explicit(&wifi_bus_owner, &expected, me, memory_order_acquire,
                                                  memory_order_relaxed)) {
        expected = -1;
        cpu_relax();
    }
    bus_taken();
}

bool wifi_bus_trylock(void)
{
    int expected = -1;
    if (!atomic_compare_exchange_strong_explicit(&wifi_bus_owner, &expected, cpu_id(), memory_order_acquire,
                                                 memory_order_relaxed))
        return false;   // ほかのところ（同じコアの割り込まれた処理も）が使っている
    bus_taken();
    return true;
}

// read_pending: 持っている間に届いたものを、外す前に読む。lwIP の送信の中（wifi_send_eth）では読まない
// （届いたものを lwIP に渡すと、送信の途中の lwIP に入り直してしまう。割り込みを上げさせれば、lwIP のロックを
// 外したところで割り込みが読む）
void wifi_bus_release(bool read_pending)
{
    if (wifi_bus_depth > 1) {
        wifi_bus_depth--;
        return;
    }
    if (wifi_chip_info.irq_mode && wifi_chip_info.running) {
        // 読むとチップは割り込みを下げる。続けて届く間は 8 回まで
        for (int i = 0; read_pending && i < 8 && sdio_card_irq_pending(); i++) {
            wifi_poll_rx();
            wifi_flush_tx();
        }
        sdio_card_irq_signal(true);
    }
    wifi_bus_depth = 0;
    atomic_store_explicit(&wifi_bus_owner, -1, memory_order_release);
}

void wifi_bus_unlock(void)
{
    wifi_bus_release(true);
}

static uint8_t rxbuf[MAX_FRAME + 512];
static uint8_t txbuf[MAX_FRAME + 512];
static uint16_t dcmd_id;
struct dcmd_reply {
    bool waiting, done;
    uint16_t id;
    uint32_t status, flags;
    uint8_t *buf;
    uint32_t len;
};

static struct dcmd_reply pending;

uint32_t wifi_le32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

void wifi_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// 機能 2 を n バイト（4 の倍数）読み書きする。512 を超える分はブロックモードと残りに分ける
static bool f2_rw(bool write, uint8_t *p, uint32_t n)
{
    if (!wifi_set_window(CHIPCOMMON_BASE))
        return false;
    uint32_t blocks = n > F2_BLOCKSIZE ? n / F2_BLOCKSIZE * F2_BLOCKSIZE : 0;
    if (blocks && !sdio_rw_extended(write, 2, F2_ADDR, write, p, blocks))
        return false;
    uint32_t rest = n - blocks;
    return rest == 0 || sdio_rw_extended(write, 2, F2_ADDR, write, p + blocks, rest);
}

static void handle_frame(uint8_t *f, uint32_t len, uint32_t chan, uint32_t doff)
{
    if (chan == SDPCM_CONTROL_CHANNEL) {
        if (len < doff + BCDC_DCMD_LEN)
            return;
        uint8_t *d = f + doff;
        uint32_t flags = wifi_le32(d + 8);
        if (!pending.waiting || (flags >> BCDC_DCMD_ID_SHIFT) != pending.id)
            return;
        pending.status = wifi_le32(d + 12);
        pending.flags = flags;
        uint32_t n = len - doff - BCDC_DCMD_LEN;
        if (n > pending.len)
            n = pending.len;
        if (pending.buf)
            memcpy(pending.buf, d + BCDC_DCMD_LEN, n);
        pending.done = true;
        return;
    }
    if (chan == SDPCM_GLOM_CHANNEL) {
        wifi_chip_info.rx_glom++;     // まとめた枠（扱わない。bus:txglom を 0 にして、送らせない）
        return;
    }
    if (chan == SDPCM_EVENT_CHANNEL) {
        wifi_chip_info.rx_events++;
        wifi_handle_event(f + doff, len - doff);
        return;
    }
    else if (chan == SDPCM_DATA_CHANNEL) {
        wifi_chip_info.rx_data++;
        // BCDC の頭（4 バイト）と data_offset（4 バイト単位）の後が Ethernet のフレーム
        if (len < doff + BCDC_HEADER_LEN)
            return;
        uint8_t *d = f + doff;
        uint32_t off = BCDC_HEADER_LEN + d[3] * 4;
        if (len - doff > off + 14 && wifi_rx_hook)
            wifi_rx_hook(d + off, len - doff - off);
    }
}

// チップから届いている枠をすべて読む（SDIO のコアの intstatus を見て）
void wifi_poll_rx(void)
{
    uint32_t st = wifi_rd(wifi_sdio_core + SD_INTSTATUS);
    if (st == 0xFFFFFFFFU)
        return;
    // 知らせてもらうことにしているビット（hostintmask）は、読んだら全部消す（brcmfmac の dpc と同じ。残すと、
    // チップが割り込みを上げ続ける）
    if (st & (I_HMB_SW_MASK | I_CHIPACTIVE))
        wifi_wr(wifi_sdio_core + SD_INTSTATUS, st & (I_HMB_SW_MASK | I_CHIPACTIVE));
    if (st & I_HMB_HOST_INT) {
        wifi_chip_info.mailbox = wifi_rd(wifi_sdio_core + SD_TOHOSTMAILBOXDATA);
        wifi_wr(wifi_sdio_core + SD_TOSBMAILBOX, SMB_INT_ACK);
    }
    if (!(st & I_HMB_FRAME_IND))
        return;
    for (int k = 0; k < 32; k++) {
        if (!f2_rw(false, rxbuf, FIRSTREAD))
            return;
        uint32_t len = rxbuf[0] | (rxbuf[1] << 8), chk = rxbuf[2] | (rxbuf[3] << 8);
        if ((len | chk) == 0)
            return;                         // もうない
        if ((uint16_t)~(len ^ chk) || len < SDPCM_HDRLEN || len > MAX_FRAME) {
            wifi_chip_info.rx_errors++;
            return;
        }
        if (len > FIRSTREAD && !f2_rw(false, rxbuf + FIRSTREAD, (len - FIRSTREAD + 3) & ~3U))
            return;
        uint32_t sw = wifi_le32(rxbuf + 4), sw2 = wifi_le32(rxbuf + 8);
        uint32_t chan = (sw >> 8) & 0xF, doff = sw >> 24;
        uint8_t max = (uint8_t)(sw2 >> 8);
        if ((uint8_t)(max - wifi_tx_seq) <= 0x40)
            wifi_tx_max = max;
        if (doff < SDPCM_HDRLEN || doff > len)
            continue;
        wifi_chip_info.rx_frames++;
        handle_frame(rxbuf, len, chan, doff);
    }
}

static bool have_credit(void)
{
    uint8_t d = (uint8_t)(wifi_tx_max - wifi_tx_seq);
    return d != 0 && !(d & 0x80);
}

// 枠を送る。wait なら送ってよい番号が来るまで 1 秒まで待つ（来なければ false）
bool wifi_send_frame(uint32_t chan, const uint8_t *data, uint32_t len, bool wait)
{
    uint32_t total = SDPCM_HDRLEN + len;
    if (total > MAX_FRAME)
        return false;
    uint64_t end = timer_now_us() + 1000000;
    while (!have_credit()) {
        if (!wait || timer_now_us() > end)
            return false;   // 送ってよい番号がない
        wifi_poll_rx();
    }
    uint32_t padded = (total + 3) & ~3U;
    if (padded > F2_BLOCKSIZE)
        padded = (padded + F2_BLOCKSIZE - 1) / F2_BLOCKSIZE * F2_BLOCKSIZE;
    memset(txbuf, 0, padded);
    txbuf[0] = (uint8_t)total;
    txbuf[1] = (uint8_t)(total >> 8);
    txbuf[2] = (uint8_t)~total;
    txbuf[3] = (uint8_t)(~total >> 8);
    wifi_put32(txbuf + 4, wifi_tx_seq | (chan << 8) | ((uint32_t)SDPCM_HDRLEN << 24));
    memcpy(txbuf + SDPCM_HDRLEN, data, len);
    if (!f2_rw(true, txbuf, padded))
        return false;
    wifi_tx_seq++;
    return true;
}

int wifi_ioctl(uint32_t cmd, bool set, void *buf, uint32_t len)
{
    if (!wifi_chip_info.running)
        return -1;
    wifi_bus_lock();
    int r = ioctl_locked(cmd, set, buf, len);
    wifi_bus_unlock();
    return r;
}

static int ioctl_locked(uint32_t cmd, bool set, void *buf, uint32_t len)
{
    static uint8_t msg[BCDC_DCMD_LEN + 1600];
    if (len > sizeof msg - BCDC_DCMD_LEN)
        return -1;
    uint16_t id = ++dcmd_id;
    wifi_put32(msg, cmd);
    wifi_put32(msg + 4, len);
    wifi_put32(msg + 8, ((uint32_t)id << BCDC_DCMD_ID_SHIFT) | (set ? BCDC_DCMD_SET : 0));
    wifi_put32(msg + 12, 0);
    memcpy(msg + BCDC_DCMD_LEN, buf, len);
    pending.waiting = true;
    pending.done = false;
    pending.id = id;
    pending.buf = set ? nullptr : buf;
    pending.len = len;
    if (!wifi_send_frame(SDPCM_CONTROL_CHANNEL, msg, BCDC_DCMD_LEN + len, true)) {
        pending.waiting = false;
        return -2;
    }
    uint64_t end = timer_now_us() + 1000000;
    while (!pending.done && timer_now_us() < end)
        wifi_poll_rx();
    pending.waiting = false;
    if (!pending.done)
        return -3;          // 答えが来ない
    return (pending.flags & BCDC_DCMD_ERROR) ? (int)pending.status : 0;
}

// 名前で読み書きする設定（iovar。「名前\0値」を WLC_GET_VAR・WLC_SET_VAR で）
int wifi_iovar_get(const char *name, void *out, uint32_t len)
{
    static uint8_t buf[1600];
    uint32_t n = (uint32_t)strlen(name) + 1;
    uint32_t total = n > len ? n : len;
    if (total > sizeof buf)
        return -1;
    wifi_bus_lock();     // buf を共有するので、組み立てから答えを写すまでロックの中で（ほかのコアからも呼ばれる）
    memset(buf, 0, total);
    memcpy(buf, name, n);
    int r = wifi_ioctl(WLC_GET_VAR, false, buf, total);
    if (r == 0)
        memcpy(out, buf, len);
    wifi_bus_unlock();
    return r;
}

int wifi_iovar_set(const char *name, const void *val, uint32_t len)
{
    static uint8_t buf[1600];
    uint32_t n = (uint32_t)strlen(name) + 1;
    if (n + len > sizeof buf)
        return -1;
    wifi_bus_lock();     // buf を共有するので（wifi_iovar_get と同じ）
    memcpy(buf, name, n);
    memcpy(buf + n, val, len);
    int r = wifi_ioctl(WLC_SET_VAR, true, buf, n + len);
    wifi_bus_unlock();
    return r;
}
