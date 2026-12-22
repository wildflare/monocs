// 割り込みの振り分け
// BCM2837 には GIC がなく、コアごとの割り込み要因は ARM ローカル周辺で読む。
// 出典: BCM2836 ARM-local peripherals（QA7_rev3.4）4.6 節、4.10 節

#include "irq.h"
#include "bcm2837.h"
#include "mmio.h"
#include "timer.h"
#include "uart.h"
#include "usb.h"
#include "wifi.h"
#include "../../net/net.h"
#include "pmu.h"

// CORE0_TIMER_IRQCNTL / CORE0_IRQ_SOURCE のビット
// EL2 から EL1 に降りて非セキュアで動くため、物理タイマーは CNTPNSIRQ を使う
#define TIMER_CNTPNSIRQ     (1U << 1)

void irq_init(void)
{
    // 非セキュア物理タイマーの割り込みをコア 0 の IRQ に配送する
    mmio_write32(CORE0_TIMER_IRQCNTL, TIMER_CNTPNSIRQ);
    // コア 0 のメールボックス 0 の割り込み（ほかのコアからの「起きて」。irq_wake_core0）
    // メールボックス 1 は FIQ で（割り込みを止めたまま固まったときに調べる。board_probe_core0）
    mmio_write32(CORE0_MBOX_IRQCNTL, 1 | MBOX_IRQCNTL_FIQ1);
    mmio_write32(LOCAL_PM_ROUTING_SET, 0xF);    // 性能カウンタ（PMU）のあふれを、各コアの IRQ に
}

// ほかのコアから、コア 0 を起こす（2026-12-03）。コア 0 は待つ間 wfi で眠り、割り込みでしか起きない（sev では
// 起きない）。Wi-Fi の受信をサービスのコアでするとき（os/board/rpi3/wifi.c）、アプリが待っているデータが届いたことを
// 知らせる（知らせないと、次の 10ms のタイマーまで寝たままで、ping の往復が 1 → 10ms になった）
void irq_wake_core0(void)
{
    mmio_write32(CORE0_MBOX0_SET, 1);
}

// 要因のない割り込み（source 0）の数（uptime）
static unsigned long spurious;

unsigned long irq_spurious(void)
{
    return spurious;
}

void irq_dispatch(void)
{
    uint32_t source = mmio_read32(CORE0_IRQ_SOURCE);

    // 要因が 0: 割り込みを受けてから要因を読むまでに、線が下がった（2026-12-07）。Wi-Fi の受信をサービスのコアで
    // するようになって（os/board/rpi3/wifi.c の offload）、コア 3 がバスを取るときに EMMC の割り込みを下げる
    // （bus_taken）・コア 0 が割り込みコントローラで EMMC を止める・メールボックスを消す、の書き込みと、コア 0 が
    // 割り込みを受けるのが重なると起きる。線はもう下がっているので、何もせずに戻る（害はない）
    if (source == 0) {
        spurious++;
        return;
    }

    if (source & IRQ_SOURCE_MBOX0) {
        mmio_write32(CORE0_MBOX0_CLR, 0xFFFFFFFF);  // 起こされただけ（戻ったところで待っていたものを見直す）
        __asm__ volatile("dsb sy" ::: "memory");     // 戻る前に線を下げる（下がる前に戻ると、もう一度受ける）
        if (!(source & (TIMER_CNTPNSIRQ | IRQ_SOURCE_GPU | IRQ_SOURCE_PMU)))
            return;
    }

    if (source & IRQ_SOURCE_PMU) {
        pmu_handle_irq();   // 性能カウンタのあふれ（シェルの perf の間。os/arch/aarch64/pmu.c）
        if (!(source & (TIMER_CNTPNSIRQ | IRQ_SOURCE_GPU)))
            return;
    }
    if (source & (TIMER_CNTPNSIRQ | IRQ_SOURCE_GPU)) {
        if (source & TIMER_CNTPNSIRQ) {
            timer_handle_irq();
            net_timer();    // lwIP のタイマー（TCP の再送など）
        }
        if ((source & IRQ_SOURCE_GPU) && (mmio_read32(IRQ_PENDING_2) & IRQ_UART))
            uart_handle_irq();
        if ((source & IRQ_SOURCE_GPU) && (mmio_read32(IRQ_PENDING_1) & IRQ_USB))
            usb_handle_irq();
        if ((source & IRQ_SOURCE_GPU) && (mmio_read32(IRQ_PENDING_2) & IRQ_EMMC))
            wifi_handle_irq();  // 内蔵 Wi-Fi のチップが「読むものがある」と知らせた
        // サービスのコア（os/kernel/svc.c）は wfe で眠っている。タイマーやネットワークの受信のたびに起こす
        __asm__ volatile("dsb sy\n\tsev" ::: "memory");
        return;
    }

    spurious++;     // ほかの要因（使っていない）
    uart_puts("\n*** unknown IRQ source ");
    uart_puthex(source);
    uart_puts("\n");
}
