// コアを起こす・コア間の知らせ（Raspberry Pi Zero 2 W・BCM2837。os/board/board.h）
// 出典: BCM2836 ARM-local peripherals（QA7_rev3.4）4.6・4.10 節（メールボックス・割り込みの要因・配送）。
// コア n の飛び先は 0xD8 + 8n 番地（ファームウェアのスピンテーブル。デバイスツリーの cpu-release-addr。
// bcm2710-rpi-zero-2-w.dtb で確かめた。QEMU の raspi3b も同じ）
#include "board.h"
#include "cpu.h"
#include "bcm2837.h"
#include "mmio.h"
#include "mmu.h"

#define SPIN_TABLE 0xD8

void board_cores_release(const void *entry)
{
    // スピンテーブルに飛び先を書き、キャッシュから書き戻す（待っているコアはキャッシュを使っていない）
    mmu_map_page0(true);
    for (int core = 1; core < BOARD_CORES; core++) {
        // 小さな固定の番地なので、コンパイラの範囲検査を避けて str で書く
        uintptr_t slot = SPIN_TABLE + 8 * core;
        __asm__ volatile("str %0, [%1]\n\tdc civac, %1" :: "r"((uintptr_t)entry), "r"(slot) : "memory");
    }
    dsb_sy();
    mmu_map_page0(false);
    cpu_wake_others();
}

void board_core_irq_init(int core)
{
    // このコアのメールボックス 0 の割り込みを許可する（中断の知らせ）
    mmio_write32(CORE0_MBOX_IRQCNTL + 4 * core, 1);
    // このコアのタイマー（CNTPNS）の割り込みも、このコアに（スレッドを時間で交代するとき。os/kernel/sched.c）
    mmio_write32(CORE0_TIMER_IRQCNTL + 4 * core, IRQ_SOURCE_CNTPNS);
}

void board_ipi_send(int core, uint32_t bits)
{
    mmio_write32(CORE0_MBOX0_SET + 16 * core, bits);
}

void board_probe_core0(void)
{
    mmio_write32(CORE0_MBOX1_SET, 1);
}

void board_probe_taken(void)
{
    mmio_write32(CORE0_MBOX1_CLR, 0xFFFFFFFF);
    dsb_sy();       // 戻る前に線を下げる
}

uint32_t board_ipi_take(int core)
{
    uint32_t bits = mmio_read32(CORE0_MBOX0_CLR + 16 * core);
    mmio_write32(CORE0_MBOX0_CLR + 16 * core, 0xFFFFFFFF);
    return bits;
}

unsigned board_core_irq_source(int core)
{
    uint32_t src = mmio_read32(CORE0_IRQ_SOURCE + 4 * core);
    unsigned r = 0;
    if (src & IRQ_SOURCE_MBOX0)
        r |= BOARD_IRQ_IPI;
    if (src & IRQ_SOURCE_PMU)
        r |= BOARD_IRQ_PMU;
    if (src & IRQ_SOURCE_CNTPNS)
        r |= BOARD_IRQ_TIMER;
    if (src & IRQ_SOURCE_GPU)
        r |= BOARD_IRQ_DEVICE;
    return r;
}
