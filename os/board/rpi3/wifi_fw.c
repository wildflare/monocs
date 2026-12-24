// Wi-Fi のファームウェアの読み込みと起動、そのログ、CLM（国ごとの決まり）と始めの設定

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wifi.h"
#include "sdio.h"
#include "le.h"
#include "timer.h"
#include "wifi_int.h"

#define CID_TYPE(id)                (((id) >> 28) & 0xF)    // 1 = AXI（AI）
#define CORE_SDIO_DEV               0x829
#define SD_HOSTINTMASK              0x24
#define SD_TOSBMAILBOXDATA          0x48
#define SDPCM_PROT_VERSION          4
#define SMB_DATA_VERSION_SHIFT      16
#define SBSDIO_FORCE_HT             0x02
#define SBSDIO_HT_AVAIL_REQ         0x10
#define SBSDIO_WATERMARK            0x10008
#define DEFAULT_F2_WATERMARK        0x08
#define F2_READY_TIMEOUT_US         3000000

// ---- ファームウェアの読み込み（sdio.c の brcmf_sdio_download_firmware と brcmf_sdio_firmware_callback）----

// ファイルを丸ごと読む（終わりに 0 を 4 バイト足す）。使い終わったら free
static uint8_t *read_file(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return nullptr;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = n > 0 ? calloc(1, (size_t)n + 4) : nullptr;
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = nullptr;
    }
    fclose(f);
    *size = buf ? (uint32_t)n : 0;
    return buf;
}

static bool is_nvram_char(char c)
{
    return c != '#' && c >= 0x20 && c < 0x7F;
}

// nvram の文字（「名前=値」の行）を、ファームウェアに渡す形にする（firmware.c の brcmf_fw_nvram_strip と同じ:
// 行ごとに NUL で区切り、# からと空の行は捨てる。boardrev がなければ足す。4 バイトにそろえ、最後に長さの印）。
// out は len + 64 バイト以上
static uint32_t nvram_strip(const char *in, uint32_t len, uint8_t *out)
{
    const char *p = in, *end = in + len;
    uint32_t o = 0;
    bool boardrev = false;
    while (p < end) {
        if (*p != '#' && (!is_nvram_char(*p) || *p == ' ')) {   // 行の頭の空白・改行など
            p++;
            continue;
        }
        const char *line = p;
        while (p < end && is_nvram_char(*p) && *p != '=' && *p != ' ')
            p++;
        size_t name = (size_t)(p - line);
        if (p < end && *p == '=' && !(name == 4 && !memcmp(line, "RAW1", 4))) {
            if (name == 8 && !memcmp(line, "boardrev", 8))
                boardrev = true;
            while (p < end && is_nvram_char(*p))
                p++;
            memcpy(out + o, line, (size_t)(p - line));
            o += (uint32_t)(p - line);
            out[o++] = 0;
        } else {                        // 注釈・「=」のない行・RAW1: 行の終わりまで捨てる
            while (p < end && *p != '\n')
                p++;
        }
    }
    if (!boardrev) {
        memcpy(out + o, "boardrev=0xff", 14);
        o += 14;
    }
    uint32_t padded = (o + 1 + 3) & ~3U;
    memset(out + o, 0, padded - o);
    uint32_t words = padded / 4;
    le32_put(out + padded, (~words << 16) | (words & 0xFFFF));
    return padded + 4;
}

static bool ram_write_verify(uint32_t addr, uint8_t *data, uint32_t size)
{
    if (!wifi_ram_rw(true, addr, data, size))
        return false;
    uint8_t *check = malloc(4096);
    if (!check)
        return false;
    bool ok = true;
    for (uint32_t off = 0; ok && off < size; off += 4096) {
        uint32_t n = size - off < 4096 ? size - off : 4096;
        ok = wifi_ram_rw(false, addr + off, check, n) && !memcmp(check, data + off, n);
    }
    free(check);
    return ok;
}

// ファームウェア（RAM の頭）と nvram（RAM の終わり）を書き込む。cm3・無線は止めてある
static bool load_firmware(const char *fw_path, const char *nvram_path)
{
    uint32_t fwsize, nvsize;
    uint8_t *fw = read_file(fw_path, &fwsize);
    if (!fw)
        return wifi_fail("cannot read the firmware");
    uint8_t *nvtext = read_file(nvram_path, &nvsize);
    if (!nvtext) {
        free(fw);
        return wifi_fail("cannot read the nvram");
    }
    uint8_t *nv = calloc(1, nvsize + 64);
    uint32_t nvlen = nv ? nvram_strip((const char *)nvtext, nvsize, nv) : 0;
    free(nvtext);
    wifi_chip_info.fw_size = fwsize;
    wifi_chip_info.nvram_size = nvlen;

    bool ok;
    if (!nv || fwsize + nvlen >= wifi_chip_info.ramsize)
        ok = wifi_fail("firmware too large");
    else if (!ram_write_verify(0, fw, (fwsize + 3) & ~3U))
        ok = wifi_fail("write firmware");
    else if (!ram_write_verify(wifi_chip_info.ramsize - nvlen, nv, nvlen))
        ok = wifi_fail("write nvram");
    else
        ok = true;
    free(fw);
    free(nv);
    return ok;
}

// HT（速いクロック）を頼んで、来るまで待つ
static bool request_ht_clock(void)
{
    uint8_t clk = 0;
    if (!sdio_rw_direct(true, 1, SBSDIO_FUNC1_CHIPCLKCSR, SBSDIO_HT_AVAIL_REQ, nullptr))
        return wifi_fail("HT request");
    uint64_t end = timer_now_us() + PMU_MAX_TRANSITION_US;
    do {
        if (!sdio_rw_direct(false, 1, SBSDIO_FUNC1_CHIPCLKCSR, 0, &clk))
            return wifi_fail("ChipClkCSR read");
        if ((clk & (SBSDIO_ALP_AVAIL | SBSDIO_HT_AVAIL)) == (SBSDIO_ALP_AVAIL | SBSDIO_HT_AVAIL))
            break;
        timer_delay_us(100);
    } while (timer_now_us() < end);
    if (!(clk & SBSDIO_HT_AVAIL))
        return wifi_fail("HT clock (firmware did not start?)");
    sdio_rw_direct(true, 1, SBSDIO_FUNC1_CHIPCLKCSR, clk | SBSDIO_FORCE_HT, nullptr);
    return true;
}

// 読み込んだファームウェアを動かし、機能 2（枠をやりとりする口）が使えるまで待つ
static bool boot_firmware(struct core *arm, struct core *sr, struct core *sd)
{
    // ARM を動かす（chip.c の brcmf_chip_cm3_set_active。SDIO のコアの割り込みの印を消してから）
    if (!wifi_core_is_up(sr))
        return wifi_fail("SOCRAM is down");
    wifi_wr(sd->base + SD_INTSTATUS, 0xFFFFFFFF);
    wifi_core_reset(arm, 0, 0, 0);

    if (!request_ht_clock())
        return false;
    wifi_wr(sd->base + SD_TOSBMAILBOXDATA, SDPCM_PROT_VERSION << SMB_DATA_VERSION_SHIFT);
    if (!sdio_enable_function(2, true, F2_READY_TIMEOUT_US))
        return wifi_fail("function 2 not ready");
    wifi_wr(sd->base + SD_HOSTINTMASK, I_HMB_SW_MASK | I_CHIPACTIVE);
    wifi_sdio_core = sd->base;
    wifi_tx_seq = 0xFF;      // brcmfmac と同じ（最初の 1 つは送れる）
    wifi_tx_max = 0;
    sdio_rw_direct(true, 1, SBSDIO_WATERMARK, DEFAULT_F2_WATERMARK, nullptr);

    // ファームウェアは RAM の最後の語（nvram の長さの印）を、自分の情報（sdpcm_shared）の番地に書き換える
    wifi_chip_info.shared_addr = wifi_rd(wifi_chip_info.ramsize - 4);
    return true;
}

static bool start_once(const char *fw_path, const char *nvram_path)
{
    if (!wifi_chip_info.found && !wifi_probe())
        return false;
    uint64_t t0 = timer_now_us();
    if (CID_TYPE(wifi_chip_info.chipid_reg) != 1)
        return wifi_fail("not an AXI chip");
    wifi_erom_scan();
    struct core *arm = wifi_find_core(CORE_ARM_CM3), *sr = wifi_find_core(CORE_INTERNAL_MEM);
    struct core *sd = wifi_find_core(CORE_SDIO_DEV);
    if (!arm || !sr || !sd)
        return wifi_fail("cores (ARM CM3, SOCRAM, SDIO) not found");
    wifi_set_passive();
    wifi_chip_info.ramsize = wifi_socram_size(sr);
    if (!wifi_chip_info.ramsize || wifi_chip_info.ramsize > 4 * 1024 * 1024)
        return wifi_fail("RAM size");
    if (!load_firmware(fw_path, nvram_path) || !boot_firmware(arm, sr, sd))
        return false;
    wifi_chip_info.start_us = timer_now_us() - t0;
    wifi_chip_info.running = true;
    return true;
}

// 2026-11-22: SDIO を High Speed（50MHz）で始め、ファームウェアの書き込みと読み直しがうまくいかなければ、
// 25MHz で初めからやり直す（wifi_chip_info.sdio_fallback に理由）
bool wifi_start(const char *fw_path, const char *nvram_path)
{
    if (start_once(fw_path, nvram_path))
        return true;
    if (sdio_clock_hz() <= 25000000)
        return false;
    const char *why = wifi_chip_info.error;
    sdio_set_high_speed(false);
    wifi_chip_info.found = false;
    bool ok = start_once(fw_path, nvram_path);
    wifi_chip_info.sdio_fallback = why ? why : "?";
    return ok;
}

// ---- ファームウェアのログ（wifi log）----

static uint32_t read_console(char *out, uint32_t size)
{
    uint32_t sh = wifi_chip_info.shared_addr;
    if (sh >= wifi_chip_info.ramsize)
        return 0;
    uint32_t console = wifi_rd(sh + 20);
    if (console >= wifi_chip_info.ramsize)
        return 0;
    uint32_t buf = wifi_rd(console + 8), bsize = wifi_rd(console + 12), idx = wifi_rd(console + 16);
    if (buf >= wifi_chip_info.ramsize || bsize == 0 || bsize > 65536 || idx >= bsize)
        return 0;
    uint8_t *tmp = malloc((bsize + 3) & ~3U);
    if (!tmp || !wifi_ram_rw(false, buf, tmp, (bsize + 3) & ~3U)) {
        free(tmp);
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t k = 0; k < bsize && n + 1 < size; k++) {
        char c = (char)tmp[(idx + k) % bsize];
        if (c == '\n' || c == '\t' || (c >= 0x20 && c < 0x7F))
            out[n++] = c;
    }
    out[n] = 0;
    free(tmp);
    return n;
}

uint32_t wifi_read_console(char *out, uint32_t size)
{
    if (!wifi_chip_info.running || size == 0)
        return 0;
    wifi_bus_lock();     // 割り込み・タイマーからの読み出しと重ならないように
    uint32_t n = read_console(out, size);
    wifi_bus_unlock();
    return n;
}

// ---- 動かした後の設定 ----

#define WLC_UP                  2
#define MAX_CHUNK_LEN           1400
#define DL_BEGIN                0x0002
#define DL_END                  0x0004
#define DLOAD_HANDLER_VER       1
#define DLOAD_FLAG_VER_SHIFT    12
#define DL_TYPE_CLM             2

// CLM（国ごとの電波の決まり）を読み込ませる（common.c の brcmf_c_download_blob と同じ。1400 バイトずつ）
static int load_clm(const char *path)
{
    uint32_t size;
    uint8_t *clm = read_file(path, &size);
    if (!clm)
        return -100;
    static uint8_t chunk[12 + MAX_CHUNK_LEN];
    uint16_t flag = DL_BEGIN;
    int r = 0;
    for (uint32_t off = 0; off < size && r == 0; off += MAX_CHUNK_LEN) {
        uint32_t n = size - off > MAX_CHUNK_LEN ? MAX_CHUNK_LEN : size - off;
        if (off + n >= size)
            flag |= DL_END;
        le16_put(chunk, flag | (DLOAD_HANDLER_VER << DLOAD_FLAG_VER_SHIFT));
        le16_put(chunk + 2, DL_TYPE_CLM);
        le32_put(chunk + 4, n);
        le32_put(chunk + 8, 0);
        memcpy(chunk + 12, clm + off, n);
        r = wifi_iovar_set("clmload", chunk, 12 + n);
        flag &= ~DL_BEGIN;
    }
    free(clm);
    if (r)
        return r;
    uint32_t st = 1;
    r = wifi_iovar_get("clmload_status", &st, 4);
    return r ? r : (int)st;
}

// 使うイベントを選ぶ（event_msgs は 16 バイトのビットの並び。今の値に足す）
static int select_events(void)
{
    static const uint8_t events[] = {E_SET_SSID, E_JOIN, E_AUTH, E_DEAUTH, E_DEAUTH_IND, E_ASSOC, E_DISASSOC,
                                     E_DISASSOC_IND, E_LINK, E_PSK_SUP, E_IF, E_ESCAN_RESULT};
    uint8_t mask[16] = {0};
    wifi_iovar_get("event_msgs", mask, sizeof mask);
    for (unsigned i = 0; i < sizeof events; i++)
        mask[events[i] / 8] |= (uint8_t)(1U << (events[i] % 8));
    return wifi_iovar_set("event_msgs", mask, sizeof mask);
}

static int set_country(const char *country)
{
    uint8_t c[12] = {0};
    memcpy(c, country, 2);
    le32_put(c + 4, 0xFFFFFFFFU);  // rev = -1（CLM に任せる）
    memcpy(c + 8, country, 2);
    return wifi_iovar_set("country", c, sizeof c);
}

// ファームウェアを動かした後の準備: CLM、イベントの選択、国、WLC_UP
bool wifi_setup(const char *clm_path, const char *country)
{
    if (!wifi_chip_info.running)
        return false;
    wifi_chip_info.clm_status = load_clm(clm_path);
    // チップからホストへの枠をまとめない（まとめたものは読めない。続けて届くイベントを落として、接続が
    // 時間切れになった）。
    uint32_t glom = 0;
    wifi_chip_info.glom_status = wifi_iovar_set("bus:txglom", &glom, 4);
    // 受信を割り込みで読む（チップの側の hostintmask は wifi_start で設定してある）。10ms ごとのタイマーも残す
    wifi_bus_lock();
    wifi_chip_info.irq_mode = sdio_card_irq_setup();
    wifi_bus_unlock();
    wifi_chip_info.event_status = select_events();
    if (country)
        wifi_chip_info.country_status = set_country(country);
    uint32_t zero = 0;
    wifi_chip_info.up_status = wifi_ioctl(WLC_UP, true, &zero, 4);
    return wifi_chip_info.up_status == 0;
}
