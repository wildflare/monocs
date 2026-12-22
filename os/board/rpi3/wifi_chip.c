// Wi-Fi のチップの中: バックプレーンの読み書き、コアの一覧（EROM）、コアを止める・動かす

#include "wifi.h"
#include "sdio.h"
#include "timer.h"
#include "wifi_int.h"

// 機能 1 のレジスタ（brcmfmac の sdio.h）
#define SBSDIO_FUNC1_SBADDRLOW      0x1000A
#define SBSDIO_FUNC1_SDIOPULLUP     0x1000F
#define SBSDIO_SB_OFT_ADDR_MASK     0x07FFF
#define SBSDIO_SBWINDOW_MASK        0xFFFF8000U
// CHIPCLKCSR のビット（brcmfmac の sdio.c）
#define SBSDIO_FORCE_ALP            0x01
#define SBSDIO_ALP_AVAIL_REQ        0x08
#define SBSDIO_FORCE_HW_CLKREQ_OFF  0x20
#define INIT_CLKCTL1                (SBSDIO_FORCE_HW_CLKREQ_OFF | SBSDIO_ALP_AVAIL_REQ)
#define F1_BLOCKSIZE                64
static uint32_t window = 0xFFFFFFFFU;

bool wifi_set_window(uint32_t addr)
{
    uint32_t w = addr & SBSDIO_SBWINDOW_MASK;
    if (w == window)
        return true;
    for (int i = 0; i < 3; i++)
        if (!sdio_rw_direct(true, 1, SBSDIO_FUNC1_SBADDRLOW + i, (uint8_t)(w >> (8 * (i + 1))), nullptr)) {
            window = 0xFFFFFFFFU;
            return false;
        }
    window = w;
    return true;
}

// バックプレーン（チップの中の 32 ビットの番地）の読み書き
static bool bp_read32(uint32_t addr, uint32_t *val)
{
    uint8_t b[4];
    if (!wifi_set_window(addr) ||
        !sdio_rw_extended(false, 1, (addr & SBSDIO_SB_OFT_ADDR_MASK) | SBSDIO_SB_ACCESS_2_4B_FLAG, true, b, 4))
        return false;
    *val = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
    return true;
}

static bool bp_write32(uint32_t addr, uint32_t val)
{
    uint8_t b[4] = {(uint8_t)val, (uint8_t)(val >> 8), (uint8_t)(val >> 16), (uint8_t)(val >> 24)};
    return wifi_set_window(addr) &&
           sdio_rw_extended(true, 1, (addr & SBSDIO_SB_OFT_ADDR_MASK) | SBSDIO_SB_ACCESS_2_4B_FLAG, true, b, 4);
}

struct wifi_info wifi_chip_info;

// ---- チップの中のコア（brcmfmac の chip.c。AXI のバックプレーン）----
// ChipCommon の eromptr（0xFC）が指す EROM に、コアの番号・版・レジスタの番地・ラッパーの番地が並ぶ
#define CC_EROMPTR                  0xFC
#define DMP_DESC_TYPE_MSK           0x0F
#define DMP_DESC_VALID              0x01
#define DMP_DESC_COMPONENT          0x01
#define DMP_DESC_MASTER_PORT        0x03
#define DMP_DESC_ADDRESS            0x05
#define DMP_DESC_ADDRSIZE_GT32      0x08
#define DMP_DESC_EOT                0x0F
#define DMP_COMP_PARTNUM(v)         (((v) >> 8) & 0xFFF)
#define DMP_COMP_REVISION(v)        (((v) >> 24) & 0xFF)
#define DMP_COMP_NUM_SWRAP(v)       (((v) >> 19) & 0x1F)
#define DMP_COMP_NUM_MWRAP(v)       (((v) >> 14) & 0x1F)
#define DMP_SLAVE_ADDR_BASE         0xFFFFF000U
#define DMP_SLAVE_TYPE(v)           (((v) >> 6) & 3)
#define DMP_SLAVE_TYPE_SLAVE        0
#define DMP_SLAVE_TYPE_SWRAP        2
#define DMP_SLAVE_TYPE_MWRAP        3
#define DMP_SLAVE_SIZE_TYPE(v)      (((v) >> 4) & 3)
#define DMP_SLAVE_SIZE_4K           0
#define DMP_SLAVE_SIZE_8K           1
#define DMP_SLAVE_SIZE_DESC         3
#define CORE_80211                  0x812
#define CORE_PMU                    0x827
#define CORE_GCI                    0x840
// ラッパーのレジスタ（Linux の include/linux/bcma/bcma_regs.h）
#define BCMA_IOCTL                  0x0408
#define BCMA_IOCTL_CLK              0x0001
#define BCMA_IOCTL_FGC              0x0002
#define BCMA_RESET_CTL              0x0800
#define BCMA_RESET_CTL_RESET        0x0001
#define D11_IOCTL_PHYCLOCKEN        0x0004
#define D11_IOCTL_PHYRESET          0x0008
// SOCRAM のレジスタ（chip.c の sbsocramregs）
#define SOCRAM_COREINFO             0x00
#define SOCRAM_BANKIDX              0x10
#define SOCRAM_BANKINFO             0x40
#define SOCRAM_BANKPDA              0x44
#define SRCI_SRNB(v)                (((v) >> 4) & 0xF)
#define SRCI_SRBSZ(v)               ((v) & 0xF)
#define SRCI_LSS(v)                 (((v) >> 20) & 0xF)
#define SR_BSZ_BASE                 14
#define SOCRAM_BANKINFO_SZMASK      0x7F
#define SOCRAM_BANKINFO_SZBASE      8192
uint32_t wifi_sdio_core;          // SDIO のコアのレジスタの番地
uint8_t wifi_tx_seq, wifi_tx_max;      // SDPCM の送る番号と、送ってよい番号の上限（チップが知らせる）
static struct core wifi_cores[24];
int wifi_ncores;

struct core *wifi_find_core(uint32_t id)
{
    for (int i = 0; i < wifi_ncores; i++)
        if (wifi_cores[i].id == id)
            return &wifi_cores[i];
    return nullptr;
}

uint32_t wifi_rd(uint32_t addr)
{
    uint32_t v = 0xFFFFFFFFU;
    bp_read32(addr, &v);
    return v;
}

void wifi_wr(uint32_t addr, uint32_t v)
{
    bp_write32(addr, v);
}

// コアのレジスタの番地とラッパーの番地を探す（chip.c の brcmf_chip_dmp_get_regaddr）
static bool erom_regaddr(uint32_t *ep, uint32_t *base, uint32_t *wrap)
{
    *base = *wrap = 0;
    uint32_t v = wifi_rd(*ep);
    *ep += 4;
    uint32_t desc = v & DMP_DESC_TYPE_MSK;
    if ((desc & ~DMP_DESC_ADDRSIZE_GT32) == DMP_DESC_ADDRESS)
        desc = DMP_DESC_ADDRESS;
    uint32_t wraptype;
    if (desc == DMP_DESC_MASTER_PORT) {
        wraptype = DMP_SLAVE_TYPE_MWRAP;
    } else if (desc == DMP_DESC_ADDRESS) {
        *ep -= 4;
        wraptype = DMP_SLAVE_TYPE_SWRAP;
    } else {
        *ep -= 4;
        return false;
    }
    do {
        do {
            v = wifi_rd(*ep);
            *ep += 4;
            desc = v & DMP_DESC_TYPE_MSK;
            if ((desc & ~DMP_DESC_ADDRSIZE_GT32) == DMP_DESC_ADDRESS)
                desc = DMP_DESC_ADDRESS;
            if (desc == DMP_DESC_EOT) {
                *ep -= 4;
                return false;
            }
        } while (desc != DMP_DESC_ADDRESS && desc != DMP_DESC_COMPONENT);
        if (desc == DMP_DESC_COMPONENT) {
            *ep -= 4;
            return true;
        }
        if (v & DMP_DESC_ADDRSIZE_GT32)
            *ep += 4;
        uint32_t sz = DMP_SLAVE_SIZE_TYPE(v);
        if (sz == DMP_SLAVE_SIZE_DESC) {
            uint32_t szd = wifi_rd(*ep);
            *ep += 4;
            if (szd & DMP_DESC_ADDRSIZE_GT32)
                *ep += 4;
        }
        if (sz != DMP_SLAVE_SIZE_4K && sz != DMP_SLAVE_SIZE_8K)
            continue;
        uint32_t st = DMP_SLAVE_TYPE(v);
        if (*base == 0 && st == DMP_SLAVE_TYPE_SLAVE)
            *base = v & DMP_SLAVE_ADDR_BASE;
        if (*wrap == 0 && st == wraptype)
            *wrap = v & DMP_SLAVE_ADDR_BASE;
    } while (*base == 0 || *wrap == 0);
    return true;
}

// EROM をたどってコアを数え上げる（chip.c の brcmf_chip_dmp_erom_scan）
void wifi_erom_scan(void)
{
    wifi_ncores = 0;
    uint32_t ep = wifi_rd(CHIPCOMMON_BASE + CC_EROMPTR);
    for (int guard = 0; guard < 4096 && wifi_ncores < (int)(sizeof wifi_cores / sizeof wifi_cores[0]); guard++) {
        uint32_t v = wifi_rd(ep);
        ep += 4;
        uint32_t type = v & DMP_DESC_TYPE_MSK;
        if (type == DMP_DESC_EOT)
            break;
        if (!(v & DMP_DESC_VALID) || type != DMP_DESC_COMPONENT)
            continue;
        uint32_t id = DMP_COMP_PARTNUM(v);
        uint32_t v2 = wifi_rd(ep);
        ep += 4;
        if ((v2 & DMP_DESC_TYPE_MSK) != DMP_DESC_COMPONENT)
            return;
        if (DMP_COMP_NUM_MWRAP(v2) + DMP_COMP_NUM_SWRAP(v2) == 0 && id != CORE_PMU && id != CORE_GCI)
            continue;
        uint32_t base, wrap;
        if (!erom_regaddr(&ep, &base, &wrap))
            continue;
        wifi_cores[wifi_ncores++] = (struct core){id, DMP_COMP_REVISION(v2), base, wrap};
    }
}

bool wifi_core_is_up(struct core *c)
{
    return (wifi_rd(c->wrap + BCMA_IOCTL) & (BCMA_IOCTL_FGC | BCMA_IOCTL_CLK)) == BCMA_IOCTL_CLK &&
           !(wifi_rd(c->wrap + BCMA_RESET_CTL) & BCMA_RESET_CTL_RESET);
}

static void core_disable(struct core *c, uint32_t prereset, uint32_t reset)
{
    if (!(wifi_rd(c->wrap + BCMA_RESET_CTL) & BCMA_RESET_CTL_RESET)) {
        wifi_wr(c->wrap + BCMA_IOCTL, prereset | BCMA_IOCTL_FGC | BCMA_IOCTL_CLK);
        wifi_rd(c->wrap + BCMA_IOCTL);
        wifi_wr(c->wrap + BCMA_RESET_CTL, BCMA_RESET_CTL_RESET);
        timer_delay_us(20);
        uint64_t end = timer_now_us() + 300;
        while (wifi_rd(c->wrap + BCMA_RESET_CTL) != BCMA_RESET_CTL_RESET && timer_now_us() < end)
            ;
    }
    wifi_wr(c->wrap + BCMA_IOCTL, reset | BCMA_IOCTL_FGC | BCMA_IOCTL_CLK);
    wifi_rd(c->wrap + BCMA_IOCTL);
}

void wifi_core_reset(struct core *c, uint32_t prereset, uint32_t reset, uint32_t postreset)
{
    core_disable(c, prereset, reset);
    for (int n = 0; (wifi_rd(c->wrap + BCMA_RESET_CTL) & BCMA_RESET_CTL_RESET) && n <= 50; n++) {
        wifi_wr(c->wrap + BCMA_RESET_CTL, 0);
        timer_delay_us(50);
    }
    wifi_wr(c->wrap + BCMA_IOCTL, postreset | BCMA_IOCTL_CLK);
    wifi_rd(c->wrap + BCMA_IOCTL);
}

// ARM（Cortex-M3）を止め、無線の部分と RAM をリセットする（chip.c の brcmf_chip_cm3_set_passive）
void wifi_set_passive(void)
{
    struct core *arm = wifi_find_core(CORE_ARM_CM3), *d11 = wifi_find_core(CORE_80211), *sr = wifi_find_core(CORE_INTERNAL_MEM);
    if (arm)
        core_disable(arm, 0, 0);
    if (d11)
        wifi_core_reset(d11, D11_IOCTL_PHYRESET | D11_IOCTL_PHYCLOCKEN, D11_IOCTL_PHYCLOCKEN, D11_IOCTL_PHYCLOCKEN);
    if (sr) {
        wifi_core_reset(sr, 0, 0, 0);
        if (wifi_chip_info.chip == 43430) {   // バンク 3 の付け替えを外す（43430・43439 だけ）
            wifi_wr(sr->base + SOCRAM_BANKIDX, 3);
            wifi_wr(sr->base + SOCRAM_BANKPDA, 0);
        }
    }
}

// RAM の大きさ（chip.c の brcmf_chip_socram_ramsize）
uint32_t wifi_socram_size(struct core *sr)
{
    if (!wifi_core_is_up(sr))
        wifi_core_reset(sr, 0, 0, 0);
    uint32_t ci = wifi_rd(sr->base + SOCRAM_COREINFO);
    uint32_t nb = SRCI_SRNB(ci), size = 0;
    if (sr->rev <= 7 || sr->rev == 12) {
        uint32_t lss = SRCI_LSS(ci);
        if (lss)
            nb--;
        size = nb * (1U << (SRCI_SRBSZ(ci) + SR_BSZ_BASE));
        if (lss)
            size += 1U << (lss - 1 + SR_BSZ_BASE);
    } else {
        for (uint32_t i = 0; i < nb; i++) {
            wifi_wr(sr->base + SOCRAM_BANKIDX, i);
            size += ((wifi_rd(sr->base + SOCRAM_BANKINFO) & SOCRAM_BANKINFO_SZMASK) + 1) * SOCRAM_BANKINFO_SZBASE;
        }
    }
    return size;
}

// チップの RAM を読み書きする（窓をずらしながら、F1 の CMD53 で。bcmsdh.c の brcmf_sdiod_ramrw）
bool wifi_ram_rw(bool write, uint32_t addr, uint8_t *data, uint32_t size)
{
    while (size) {
        uint32_t off = addr & SBSDIO_SB_OFT_ADDR_MASK;
        uint32_t n = 0x8000 - off;
        if (n > size)
            n = size;
        const uint32_t max_block = F1_BLOCKSIZE * 511;
        if (n > max_block)
            n = max_block;
        if (n > F1_BLOCKSIZE)
            n -= n % F1_BLOCKSIZE;
        if (!wifi_set_window(addr) ||
            !sdio_rw_extended(write, 1, off | SBSDIO_SB_ACCESS_2_4B_FLAG, true, data, n))
            return false;
        addr += n;
        data += n;
        size -= n;
    }
    return true;
}

bool wifi_fail(const char *what)
{
    wifi_chip_info.error = what;
    return false;
}

bool wifi_probe(void)
{
    wifi_chip_info = (struct wifi_info){0};
    window = 0xFFFFFFFFU;
    uint64_t t0 = timer_now_us();
    if (!sdio_init())
        return wifi_fail(sdio_error());
    wifi_chip_info.ocr = sdio_ocr();
    if (!sdio_set_block_size(1, F1_BLOCKSIZE) || !sdio_set_block_size(2, F2_BLOCKSIZE))
        return wifi_fail("block size");
    if (!sdio_enable_function(1, true, 1000000))
        return wifi_fail("enable function 1");

    // ALP（チップの遅いクロック）を頼み、来るまで待つ（brcmfmac の brcmf_sdio_buscoreprep と同じ）
    uint8_t clk;
    if (!sdio_rw_direct(true, 1, SBSDIO_FUNC1_CHIPCLKCSR, INIT_CLKCTL1, nullptr) ||
        !sdio_rw_direct(false, 1, SBSDIO_FUNC1_CHIPCLKCSR, 0, &clk) ||
        (clk & ~(SBSDIO_ALP_AVAIL | SBSDIO_HT_AVAIL)) != INIT_CLKCTL1)
        return wifi_fail("ChipClkCSR");
    uint64_t end = timer_now_us() + PMU_MAX_TRANSITION_US;
    while (!(clk & SBSDIO_ALP_AVAIL)) {
        if (timer_now_us() > end || !sdio_rw_direct(false, 1, SBSDIO_FUNC1_CHIPCLKCSR, 0, &clk))
            return wifi_fail("ALP clock");
        timer_delay_us(100);
    }
    if (!sdio_rw_direct(true, 1, SBSDIO_FUNC1_CHIPCLKCSR, SBSDIO_FORCE_HW_CLKREQ_OFF | SBSDIO_FORCE_ALP, nullptr) ||
        !sdio_rw_direct(true, 1, SBSDIO_FUNC1_SDIOPULLUP, 0, nullptr))
        return wifi_fail("ChipClkCSR (force ALP)");

    uint32_t id;
    if (!bp_read32(CHIPCOMMON_BASE, &id))
        return wifi_fail("read chip id");
    wifi_chip_info.chipid_reg = id;
    wifi_chip_info.chip = id & 0xFFFF;
    wifi_chip_info.rev = (id >> 16) & 0xF;
    wifi_chip_info.probe_us = timer_now_us() - t0;
    wifi_chip_info.found = true;
    return true;
}

const struct wifi_info *wifi_get_info(void)
{
    return &wifi_chip_info;
}
