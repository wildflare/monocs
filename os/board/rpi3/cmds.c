// この基板だけのコマンド（os/board/board.h。os/kernel/kcmd.c の表から呼ぶ）
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "cpu.h"
#include "mailbox.h"
#include "timer.h"

// CPU のサイクルカウンタ（PMCCNTR_EL0）
static uint64_t read_cycles(void)
{
    uint64_t v;
    __asm__ volatile("isb; mrs %0, pmccntr_el0" : "=r"(v));
    return v;
}

static void print_mhz(const char *name, uint32_t tag, uint32_t id)
{
    uint32_t v;
    if (mailbox_get_value(tag, id, &v))
        printf("  %-18s %u MHz\n", name, (unsigned)(v / 1000000));
    else
        printf("  %-18s (error)\n", name);
}

// クロックの確認: ファームウェアの申告と、サイクルカウンタで実測した値
// clock: クロック・温度・電圧を出す。clock arm MHz: ARM のクロックをファームウェアに頼む（実験用。config.txt の
// force_turbo=1 のときは変わらない）
int board_cmd_clock(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "arm")) {
        uint32_t got = mailbox_set_clock_rate(MBOX_CLOCK_ARM, (uint32_t)atoi(argv[2]) * 1000000U, false);
        printf("clock arm: asked %s MHz, firmware says %u MHz\n", argv[2], (unsigned)(got / 1000000));
    }
    printf("ARM:\n");
    print_mhz("current", MBOX_TAG_GET_CLOCK_RATE, MBOX_CLOCK_ARM);
    print_mhz("measured", MBOX_TAG_GET_CLOCK_RATE_MEASURED, MBOX_CLOCK_ARM);
    print_mhz("min", MBOX_TAG_GET_MIN_CLOCK_RATE, MBOX_CLOCK_ARM);
    print_mhz("max", MBOX_TAG_GET_MAX_CLOCK_RATE, MBOX_CLOCK_ARM);
    printf("CORE (VPU):\n");
    print_mhz("current", MBOX_TAG_GET_CLOCK_RATE, MBOX_CLOCK_CORE);
    print_mhz("measured", MBOX_TAG_GET_CLOCK_RATE_MEASURED, MBOX_CLOCK_CORE);
    print_mhz("max", MBOX_TAG_GET_MAX_CLOCK_RATE, MBOX_CLOCK_CORE);
    uint32_t v;
    if (mailbox_get_value(MBOX_TAG_GET_TEMPERATURE, 0, &v))
        printf("temperature %u.%u C", (unsigned)(v / 1000), (unsigned)(v % 1000 / 100));
    if (mailbox_get_value(MBOX_TAG_GET_MAX_TEMPERATURE, 0, &v))
        printf(" (max %u C)", (unsigned)(v / 1000));
    printf("\n");
    if (mailbox_get_value(MBOX_TAG_GET_THROTTLED, 0, &v))
        printf("throttled %#x\n", (unsigned)v);
    if (mailbox_get_value(MBOX_TAG_GET_VOLTAGE, MBOX_VOLTAGE_CORE, &v))
        printf("core voltage %u.%04u V\n", (unsigned)(v / 1000000), (unsigned)(v % 1000000 / 100));

    // 100ms の間に進んだサイクル数（割り込みを止めて測る）。カウンタを動かすのは PMCR_EL0.E と PMCNTENSET_EL0.C
    // （ARM ARM D7.10 PMU）
    __asm__ volatile("msr pmcr_el0, %0; msr pmcntenset_el0, %1; isb" :: "r"(1UL), "r"(1UL << 31));
    uint64_t irq = cpu_irq_save();
    uint64_t t0 = timer_now_us(), c0 = read_cycles();
    while (timer_now_us() - t0 < 100000)
        ;
    uint64_t t1 = timer_now_us(), c1 = read_cycles();
    cpu_irq_restore(irq);
    printf("cycle counter: %llu MHz\n", (unsigned long long)((c1 - c0) / (t1 - t0)));
    return 0;
}

// watchdog test hang: 割り込みを止めて回り続ける（ウォッチドッグが約 16 秒でリセットする）
// sec > 0 なら、その秒数で戻る（QEMU で、固まったときの記録を試す）
void board_hang_with_irqs_off(int sec)
{
    uint64_t f = cpu_irq_save(), t0 = cpu_counter();
    while (sec <= 0 || cpu_counter() - t0 < (uint64_t)sec * cpu_counter_hz())
        __asm__ volatile("nop");
    cpu_irq_restore(f);
}
