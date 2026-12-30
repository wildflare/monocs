// リセット・止める・ウォッチドッグ（BCM2837 の PM。os/board/board.h）
// 手順は Linux の drivers/watchdog/bcm2835_wdt.c（bcm2835_wdt_start・stop・bcm2835_power_off）による。
// PM_RSTS のパーティション 63（0x555）は、ファームウェアへの「止まる」の印（資料になく、Linux による）
#include <stdatomic.h>
#include "board.h"
#include "cpu.h"
#include "bcm2837.h"
#include "mmio.h"
#include "sd.h"

#define WDOG_TICKS      0xFFFFFU            // 1/65536 秒単位。20 ビットの最大 = 約 16 秒
#define PM_RSTC_RESET   0x00000102U         // ウォッチドッグを止める（Linux の PM_RSTC_RESET）

// QEMU（raspi3b）の電源の管理の真似は、ウォッチドッグを入れた（PM_RSTC に FULL_RESET を書いた）瞬間に
// リセットする（時間を数えない）。実機の BCM2837 のタイマーは 19.2MHz、QEMU は 62.5MHz なので、それで見分けて
// 実機でないときは使わない（止まったら止まったまま。QEMU の試験は表示を読める）
bool board_watchdog_usable(void)
{
    return cpu_counter_hz() == 19200000;
}

static void arm(uint32_t ticks)
{
    mmio_write32(PM_WDOG, PM_PASSWORD | (ticks & 0xFFFFF));
    mmio_write32(PM_RSTC, (mmio_read32(PM_RSTC) & PM_RSTC_WRCFG_CLR) | PM_PASSWORD | PM_RSTC_WRCFG_FULL_RESET);
}

void board_watchdog_start(void)
{
    arm(WDOG_TICKS);
}

// リセットを仕掛けた後は、餌をやらない。前は、仕掛けてからリセットまでの約 0.15ms に 10ms ごとのタイマーの餌が重なると、
// 約 16 秒に延びて、その後も餌が続き、リセットされなかった（2026-12-30。reboot の「watchdog did not reset」）
static atomic_bool resetting;

void board_watchdog_feed(void)
{
    if (atomic_load(&resetting))
        return;
    mmio_write32(PM_WDOG, PM_PASSWORD | (WDOG_TICKS & 0xFFFFF));
}

void board_watchdog_stop(void)
{
    mmio_write32(PM_RSTC, PM_PASSWORD | PM_RSTC_RESET);
}

void board_reset_soon(bool halt)
{
    atomic_store(&resetting, true);
    sd_settle();    // SD カードが書いている途中でリセットすると、次に起動しないことがある
    if (halt)
        mmio_write32(PM_RSTS, mmio_read32(PM_RSTS) | PM_PASSWORD | PM_RSTS_RASPBERRYPI_HALT);
    arm(10);    // 10 / 65536 秒後
}
