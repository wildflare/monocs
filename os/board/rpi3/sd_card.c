// SD カードの準備: ピン、コントローラのリセット、初期化の手順、クロック、High Speed への切り替え。
// 手順は SD Physical Layer Simplified Specification（4.2 節・4.3.10 節・4.7 節）。レジスタと手順の出典は sdhost.c の頭

#include "sdhost_int.h"
#include "../../kernel/klog.h"
#include "mailbox.h"
#include "mmio.h"
#include "timer.h"
#include "uart.h"

#define IF_COND_ARG         0x1AA
#define OCR_VOLTAGE_WINDOW  0x00FF8000U
#define OCR_HCS             (1U << 30)
#define OCR_BUSY            (1U << 31)

#define CLOCK_ID_HZ         400000
#define CLOCK_NORMAL_HZ     25000000    // デフォルトスピードモード
#define CLOCK_HIGH_HZ       50000000    // High Speed モード（SD 仕様 4.3.10。CMD6 で切り替えたカードだけ）
#define TIMEOUT_INIT_US     1000000

// 起動のときに High Speed（50MHz）にするか（2026-11-21。実機の sdtest hs 30 回で確かめて 1 に。読み出しが倍の速さ。
// カードが対応していなければ 25MHz のまま。0 にすると前と同じ 25MHz）
#define SD_HIGH_SPEED_AT_BOOT 1

static uint32_t clock_hz;       // 今の SD のクロック（set_clock が決めた実際の値）
static uint32_t hcfg;           // SDHCFG に書いた値

static void set_clock(uint32_t hz)
{
    uint32_t actual = mailbox_set_sdhost_clock(hz);
    if (!actual) {
        // ファームウェアに頼めない（QEMU）: コアのクロックから分周を計算する
        uint32_t core = mailbox_get_clock_rate(MBOX_CLOCK_CORE);
        if (!core)
            core = 250000000;
        uint32_t div = core / hz;
        if (div < 2)
            div = 2;
        if (core / div > hz)
            div++;
        div -= 2;
        if (div > 0x7FF)
            div = 0x7FF;
        mmio_write32(SDCDIV, div);
        actual = core / (div + 2);
    }
    mmio_write32(SDTOUT, actual / 2);   // タイムアウトは 0.5 秒
    clock_hz = actual;
}

static void reset_host(void)
{
    mmio_write32(SDVDD, 0);
    mmio_write32(SDCMD, 0);
    mmio_write32(SDARG, 0);
    mmio_write32(SDTOUT, 0xF00000);
    mmio_write32(SDCDIV, 0);
    mmio_write32(SDHSTS, SDHSTS_CLEAR_ALL);
    mmio_write32(SDHCFG, 0);
    mmio_write32(SDHBCT, 0);
    mmio_write32(SDHBLC, 0);
    uint32_t edm = mmio_read32(SDEDM);
    edm &= ~((SDEDM_THRESHOLD_MASK << SDEDM_READ_THRESHOLD_SHIFT) |
             (SDEDM_THRESHOLD_MASK << SDEDM_WRITE_THRESHOLD_SHIFT));
    edm |= (FIFO_THRESHOLD << SDEDM_READ_THRESHOLD_SHIFT) | (FIFO_THRESHOLD << SDEDM_WRITE_THRESHOLD_SHIFT);
    mmio_write32(SDEDM, edm);
    timer_delay_us(20000);
    mmio_write32(SDVDD, 1);
    timer_delay_us(20000);
    hcfg = SDHCFG_BUSY_IRPT_EN | SDHCFG_BLOCK_IRPT_EN | SDHCFG_SLOW_CARD | SDHCFG_WIDE_INT_BUS;
    mmio_write32(SDHCFG, hcfg);
}

static void gpio_init(void)
{
    // GPIO48〜53 を ALT0（SDHOST）にする。48、49 は GPFSEL4、50〜53 は GPFSEL5
    const uint32_t alt0 = 4;
    uint32_t sel4 = mmio_read32(GPFSEL4);
    sel4 &= ~((7U << 24) | (7U << 27));
    sel4 |= (alt0 << 24) | (alt0 << 27);
    mmio_write32(GPFSEL4, sel4);
    uint32_t sel5 = mmio_read32(GPFSEL5);
    sel5 &= ~0xFFFU;
    sel5 |= alt0 | (alt0 << 3) | (alt0 << 6) | (alt0 << 9);
    mmio_write32(GPFSEL5, sel5);

    // CMD、DAT0〜3（GPIO49〜53）をプルアップする（ペリフェラル資料 6.1 節 GPPUDCLKn の手順）
    const uint32_t pull_up = 2;
    mmio_write32(GPPUD, pull_up);
    delay_cycles(150);
    mmio_write32(GPPUDCLK1, 0x1FU << (49 - 32));
    delay_cycles(150);
    mmio_write32(GPPUD, 0);
    mmio_write32(GPPUDCLK1, 0);
}

static bool fail(const char *what)
{
    uart_puts("sd (SDHOST): ");
    uart_puts(what);
    uart_puts(" failed\n");
    return false;
}

// CMD6（SWITCH_FUNC。SD 仕様 4.3.10）: 64 バイトの状態を読む。mode 0 は調べるだけ、1 は切り替える。
// 引数の下の 4 ビットが機能のグループ 1（アクセスモード）の番号（1 = High Speed）、ほかのグループは F（変えない）
static bool switch_func(bool set, uint8_t status[64])
{
    uint32_t arg = (set ? 0x80000000u : 0) | 0x00FFFFF1u;
    sdhost_drain_fifo();
    mmio_write32(SDHBCT, 64);
    mmio_write32(SDHBLC, 1);
    bool ok = sdhost_command(6, R_SHORT | SDCMD_READ, arg, nullptr) && sdhost_pio(false, status, 64) && sdhost_wait_idle(false);
    sdhost_drain_fifo();
    if (!ok || (mmio_read32(SDHSTS) & SDHSTS_ERROR_MASK)) {
        sdhost_clear_errors();
        sdhost_kick_fsm();
        sdhost_wait_idle(false);
        return false;
    }
    return true;
}

// カードが High Speed に対応していれば切り替える（クロックは変えない）。状態の 512 ビットは
// 上位から並ぶ。グループ 1 の対応する機能はビット 415:400（バイト 12・13）、選んだ機能はビット 379:376（バイト 16 の
// 下の 4 ビット。0xF は切り替えられない）
static bool enable_high_speed(void)
{
    uint8_t st[64];
    if (!switch_func(false, st) || !(st[13] & 0x02) || (st[16] & 0x0F) != 1)
        return false;
    if (!switch_func(true, st) || (st[16] & 0x0F) != 1)
        return false;
    timer_delay_us(10);     // 切り替えは状態を送り終わってから 8 クロックの内（SD 仕様 4.3.10.4）
    return true;
}

static bool app_command(uint32_t index, uint32_t flags, uint32_t arg, uint32_t resp[4])
{
    return sdhost_command(55, R_SHORT, sdhost_card.rca, nullptr) && sdhost_command(index, flags, arg, resp);
}

// カードを初めて使えるようにする（SD 仕様 4.2 節）
bool sd_init(void)
{
    uint32_t resp[4];

    sdhost_card.ready = false;
    gpio_init();
    reset_host();
    set_clock(CLOCK_ID_HZ);

    sdhost_card.rca = 0;
    if (!sdhost_command(0, R_NONE, 0, nullptr))
        return fail("CMD0");
    // CMD8 に応答しなければ、SD 仕様 1.x のカード（SDSC のみ）
    bool v2 = sdhost_command(8, R_SHORT, IF_COND_ARG, resp);
    if (v2 && (resp[0] & 0xFFF) != IF_COND_ARG)
        return fail("CMD8 check pattern");
    if (!v2)
        sdhost_clear_errors();

    uint32_t ocr;
    uint64_t end = timer_now_us() + TIMEOUT_INIT_US;
    for (;;) {
        if (!app_command(41, R_SHORT, OCR_VOLTAGE_WINDOW | (v2 ? OCR_HCS : 0), resp))
            return fail("ACMD41");
        ocr = resp[0];
        if (ocr & OCR_BUSY)
            break;
        if (timer_now_us() > end)
            return fail("ACMD41 timeout");
        timer_delay_us(10000);
    }
    sdhost_card.high_capacity = (ocr & OCR_HCS) != 0;

    if (!sdhost_command(2, R_LONG, 0, resp))
        return fail("CMD2");
    if (!sdhost_command(3, R_SHORT, 0, resp))
        return fail("CMD3");
    sdhost_card.rca = resp[0] & 0xFFFF0000;

    set_clock(CLOCK_NORMAL_HZ);
    if (!sdhost_command(7, R_BUSY, sdhost_card.rca, resp))
        return fail("CMD7");
    if (!sdhost_card.high_capacity && !sdhost_command(16, R_SHORT, SD_SECTOR_SIZE, resp))
        return fail("CMD16");
    // 4 ビットのバスにする（ACMD6 の引数 2 = 4 ビット）
    if (!app_command(6, R_SHORT, 2, resp))
        return fail("ACMD6");
    hcfg |= SDHCFG_WIDE_EXT_BUS;
    mmio_write32(SDHCFG, hcfg);

    sdhost_card.ready = true;
    if (SD_HIGH_SPEED_AT_BOOT) {
        if (enable_high_speed())
            set_clock(CLOCK_HIGH_HZ);
        else
            klog_printf("sd: the card does not switch to high speed; staying at %u MHz", (unsigned)(clock_hz / 1000000));
    }
    return true;
}

uint32_t sd_clock_hz(void)
{
    return sdhost_card.ready ? clock_hz : 0;
}
