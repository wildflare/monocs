// 割り込みの振り分け
// BCM2837 には GIC がなく、コアごとの割り込み要因は ARM ローカル周辺で読む。
// 出典: BCM2836 ARM-local peripherals（QA7_rev3.4）4.6 節、4.10 節

#include "irq.h"
#include "board.h"
#include "bcm2837.h"
#include "cpu.h"
#include "mmio.h"
#include "sysreg.h"
#include "timer.h"
#include "uart.h"
#include "usb.h"
#include "wifi.h"
#include "../../net/net.h"
#include "pmu.h"
#include "../../kernel/waitprof.h"
#include "../../kernel/klog.h"
#include "../../kernel/smp.h"
#include "../../kernel/spin.h"
#include "../../kernel/svc.h"
#include <stdatomic.h>

// ---- GPU の割り込み（USB・UART・EMMC）を受けるコア ----
// ふだんはコア 0。アプリが動いていてサービスのコアが回っている間は、サービスのコア（3）で受ける（2026-12-26。wifi.c の
// offload_update から）。USB イーサネットで受け取り続けると、その処理（FIFO の読み出しと lwIP）でコア 0 の main が
// 20〜40µs 遅れていた。サービスのコアが止まった・答えないときは、コア 0 のタイマーが取り戻す（route_check）
static atomic_int gpu_core;             // 今、受けるコア
static atomic_flag route_lock = ATOMIC_FLAG_INIT;
static atomic_ulong device_irqs;        // コア 0 のほかで受けた数

void irq_route_devices(int core)
{
    if (atomic_load(&gpu_core) == core)
        return;
    // コア 0（アプリの始め・終わり）とサービスのコア（回り始め・終わり）が重なっても、覚えた値とレジスタを同じに
    uint64_t daif = spin_lock_irq(&route_lock);
    atomic_store(&gpu_core, core);
    mmio_write32(LOCAL_GPU_ROUTING, (uint32_t)core);    // 上がったままの割り込みは、新しいコアに届く
    dsb_sy();
    spin_unlock_irq(&route_lock, daif);
}

int irq_device_core(void) { return atomic_load(&gpu_core); }
unsigned long irq_device_count(void) { return atomic_load(&device_irqs); }

void irq_init(void)
{
    mmio_write32(LOCAL_GPU_ROUTING, 0);     // リセットの前の値が残っているかもしれない
    // 非セキュア物理タイマーの割り込みをコア 0 の IRQ に配送する
    mmio_write32(CORE0_TIMER_IRQCNTL, IRQ_SOURCE_CNTPNS);
    // コア 0 のメールボックス 0 の割り込み（ほかのコアからの「起きて」。board_wake_core0）
    // メールボックス 1 は FIQ で（割り込みを止めたまま固まったときに調べる。board_probe_core0）
    mmio_write32(CORE0_MBOX_IRQCNTL, 1 | MBOX_IRQCNTL_FIQ1);
    mmio_write32(LOCAL_PM_ROUTING_SET, 0xF);    // 性能カウンタ（PMU）のあふれを、各コアの IRQ に
}

// ほかのコアから、コア 0 を起こす（2026-12-03）。コア 0 は待つ間 wfi で眠り、割り込みでしか起きない（sev では
// 起きない）。Wi-Fi の受信をサービスのコアでするとき（os/board/rpi3/wifi.c）、アプリが待っているデータが届いたことを
// 知らせる（知らせないと、次の 10ms のタイマーまで寝たままで、ping の往復が 1 → 10ms になった）
void board_wake_core0(void)
{
    mmio_write32(CORE0_MBOX0_SET, 1);
}

// 要因のない割り込み（source 0）の数（uptime）
static unsigned long spurious;

unsigned long irq_spurious(void)
{
    return spurious;
}

// GPU の割り込み（割り込みコントローラの要因）
static void dispatch_gpu(void)
{
    if (mmio_read32(IRQ_PENDING_2) & IRQ_UART)
        uart_handle_irq();
    if (mmio_read32(IRQ_PENDING_1) & IRQ_USB)
        usb_handle_irq();
    if (mmio_read32(IRQ_PENDING_2) & IRQ_EMMC)
        wifi_handle_irq();  // 内蔵 Wi-Fi のチップが「読むものがある」と知らせた
}

// サービスのコアで受けたもの（os/kernel/smp.c の smp_handle_irq から）。コア 0 が wfi で眠って待っていれば起こす。
// 起きていれば知らせない（main の邪魔をしない）
void board_device_irq(void)
{
    atomic_fetch_add_explicit(&device_irqs, 1, memory_order_relaxed);
    dispatch_gpu();
    cpu_wake_waiters();
}

// コア 0 のタイマーから: サービスのコアに任せたのに、USB・UART の割り込みが 3 回続けて（約 30ms）上がったまま
// 1 つも受けていない（割り込みを止めて固まった）か、例外で待機に戻ったら、コア 0 で受ける形に戻す
static void route_check(void)
{
    static unsigned long last;
    static int waited;
    if (atomic_load_explicit(&gpu_core, memory_order_relaxed) == 0) {
        waited = 0;
        return;
    }
    bool pending = (mmio_read32(IRQ_PENDING_2) & IRQ_UART) || (mmio_read32(IRQ_PENDING_1) & IRQ_USB);
    unsigned long now = atomic_load_explicit(&device_irqs, memory_order_relaxed);
    waited = pending && now == last ? waited + 1 : 0;
    last = now;
    if (waited >= 3 || !smp_busy(SVC_CORE)) {
        irq_route_devices(0);
        klog_printf("irq: core %d does not take device interrupts; back to core 0", SVC_CORE);
        waited = 0;
    }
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

    if (!(source & (IRQ_SOURCE_CNTPNS | IRQ_SOURCE_MBOX0 | IRQ_SOURCE_GPU | IRQ_SOURCE_PMU))) {
        spurious++;     // ほかの要因（使っていない）
        uart_puts("\n*** unknown IRQ source ");
        uart_puthex(source);
        uart_puts("\n");
        return;
    }

    waitprof_irq(source == IRQ_SOURCE_CNTPNS);      // perf wait: 何で目を覚ましたか
    if (source & IRQ_SOURCE_MBOX0) {
        mmio_write32(CORE0_MBOX0_CLR, 0xFFFFFFFF);  // 起こされただけ（戻ったところで待っていたものを見直す）
        dsb_sy();                                   // 戻る前に線を下げる（下がる前に戻ると、もう一度受ける）
    }
    if (source & IRQ_SOURCE_PMU)
        pmu_handle_irq();   // 性能カウンタのあふれ（シェルの perf の間。os/arch/aarch64/pmu.c）
    if (source & IRQ_SOURCE_CNTPNS) {
        timer_handle_irq();
        route_check();
        net_timer();        // lwIP のタイマー（TCP の再送など）
    }
    if (source & IRQ_SOURCE_GPU)
        dispatch_gpu();
    // サービスのコア（os/kernel/svc.c）は wfe で眠っている。タイマーやネットワークの受信のたびに起こす
    if (source & (IRQ_SOURCE_CNTPNS | IRQ_SOURCE_GPU))
        cpu_wake_others();
}
