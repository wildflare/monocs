// ARM 汎用タイマー（EL1 物理タイマー CNTP）で TIMER_HZ のティックを作る
// 出典: ARM DDI 0487 D11（Generic Timer）、D13.8（CNTP_CTL_EL0 など）

#include <stdatomic.h>
#include "cpu.h"
#include "board.h"
#include "timer.h"
#include "../../kernel/smp.h"
#include "../../kernel/tryboot.h"
#include "../../kernel/watchdog.h"
#include "../../kernel/svc.h"
#include "../../kernel/sched.h"
#include "../../kernel/waitprof.h"
#include "led.h"
#include "uart.h"
#include "sysreg.h"
#include "../../libc/signal_os.h"

// DAIF の I（IRQ を止めている）。Arm ARM の PSTATE.DAIF（MRS で読むとビット 7）
#define DAIF_I (1u << 7)

// CNTP_CTL_EL0 のビット
#define CNTP_CTL_ENABLE     (1U << 0)

static volatile uint64_t ticks;
static uint64_t interval;
static bool running;            // ティックの割り込みが動いている（cpu_idle で眠っても起きられる）
static uint64_t idle_count;     // cpu_idle で眠っていた時間（CNTPCT の数）

// コア 0 が wfi で眠っている（cpu_wake_waiters が、割り込みで起こすかを決める）
static atomic_bool sleeping;
static atomic_bool wake_pending;    // 起こす知らせがあった（眠る直前に来たものを落とさないように）

void timer_init(void)
{
    // CNTFRQ_EL0 はファームウェア（実機）または QEMU が設定済み
    interval = read_sysreg(cntfrq_el0) / TIMER_HZ;
    write_sysreg(cntp_cval_el0, read_sysreg(cntpct_el0) + interval);
    write_sysreg(cntp_ctl_el0, CNTP_CTL_ENABLE);
    isb();
    running = true;
}

// コア 0 を次の割り込みまで眠らせる（wfi。省電力）。割り込みはすべてコア 0 に届くので（タイマーは
// 1 / TIMER_HZ 秒ごと、UART・USB の受信はすぐ）、待つ間に呼べば、遅れはせいぜい 1 ティック。
// wfi は PSTATE.I で割り込みを止めていても、割り込みが来れば起きる（ARM DDI 0487 D1.16.2）。条件を
// 調べてから眠るまでの間に割り込みが来て、次の割り込みまで寝過ごすのを避けたいときは、割り込みを
// 止めて条件を調べてから呼び、その後で割り込みを戻す（uart_wait_input）。
// コア 1〜3 には割り込みが来ないので、何もしない（呼んだ側が回り続ける）
void cpu_idle(void)
{
    if (!running || cpu_id() != 0)
        return;
    uint64_t t0 = read_sysreg(cntpct_el0);
    // cpu_wake_waiters と対: 向こうは「知らせ → 眠っているか」、こちらは「眠る印 → 知らせ」の順に見るので、
    // どちらかが必ず気づく（どちらも seq_cst）
    atomic_store(&sleeping, true);
    if (!atomic_exchange(&wake_pending, false))
        __asm__ volatile("dsb sy\n\twfi" ::: "memory");
    atomic_store_explicit(&sleeping, false, memory_order_relaxed);
    uint64_t t1 = read_sysreg(cntpct_el0);
    idle_count += t1 - t0;
    waitprof_note(WAIT_SLEEP, nullptr, t0, t1);
    if (!(read_sysreg(daif) & DAIF_I))
        signal_point();     // 割り込みが入る状態で待っていたら、届いたシグナルを渡す（os/libc/signal.c）
}

// データが届いた・空きができたとき、待っているコアを全部起こす（2026-12-28）。コア 1〜3 は wfe なので sev で、コア 0 は
// wfi なので割り込みで。前は sev だけの所（pipe・ループバックなど）があり、main が 10ms ごとのタイマーまで気づかなかった
void cpu_wake_waiters(void)
{
    cpu_wake_others();
    if (cpu_id() == 0)
        return;
    atomic_store(&wake_pending, true);
    if (atomic_load(&sleeping))
        board_wake_core0();
}

// このコアのタイマーのイベントストリーム（CNTKCTL_EL1。S3_0_C14_C1_0: slimcc の内蔵アセンブラは名前を知らない）。
// 入れている間は、約 0.85ms ごと（実機 19.2MHz ÷ 2^14）に wfe が起きる（割り込みにはならない）。割り込みの来ない
// コア 1〜3 が、眠りながら時間を見るのに使う（サービスのコア、pthread の時間切れのある待ち）。
// EVNTI（ビット 7:4）= 13: カウンタのビット 13 が変わるたび、EVNTEN（ビット 2）。
// 出典: Arm Architecture Reference Manual（CNTKCTL_EL1、D11.2.4 の Event streams）
#define EVNT_BITS   (0xFUL << 4 | 1UL << 3 | 1UL << 2)
#define EVNT_ON     (13UL << 4 | 1UL << 2)

static uint64_t read_cntkctl(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, S3_0_C14_C1_0" : "=r"(v));
    return v;
}

static void write_cntkctl(uint64_t v)
{
    __asm__ volatile("msr S3_0_C14_C1_0, %0\n\tisb" : : "r"(v));
}

void cpu_event_stream(bool on)
{
    write_cntkctl((read_cntkctl() & ~EVNT_BITS) | (on ? EVNT_ON : 0));
}

// 短い待ち（nanosleep などの終わりの 10ms まで）で、コアを休ませる（2026-12-26。前は時計を見て回り続けた）。
// イベントストリームを約 7µs ごと（8µs 以下でいちばん長い 2 のべき乗）にして wfe で眠り、寝過ごさないよう、
// その 1 回分と 3µs ほど手前からは回って待つ。実機で 1ms ごとに起きるとき、眠っているのは約 98%、遅れは変わらない。
// 設定は眠る前に毎回書く（同じコアで交代したほかのスレッドが変えていることがある）。眠っている途中でアプリ・サービスが
// 止められると戻す所を通らないので、app.c の leave・smp.c の secondary_main・svc_run.c が戻す
void cpu_sleep_until(uint64_t end)
{
    uint64_t freq = read_sysreg(cntfrq_el0), old = read_cntkctl(), t0 = read_sysreg(cntpct_el0);
    unsigned bit = 0;
    while (bit < 15 && (4UL << bit) <= freq / 125000)
        bit++;
    uint64_t margin = (2UL << bit) + freq / 300000;     // カウンタのビット bit が立つのは 2^(bit + 1) 回に 1 回
    if (t0 + margin < end) {
        do {
            write_cntkctl((old & ~EVNT_BITS) | (uint64_t)bit << 4 | 1UL << 2);
            __asm__ volatile("wfe" ::: "memory");
            uint64_t t1 = read_sysreg(cntpct_el0);
            cpu_idle_account(t1 - t0);
            t0 = t1;
        } while (t0 + margin < end);
        write_cntkctl(old);
    }
    while (timer_count() < end)
        ;
}

void cpu_wait(void)
{
    if (cpu_id() == 0) {
        cpu_idle();
        return;
    }
    if (!running)
        return;
    if (sched_yield_wait())
        return;     // 同じコアのほかのスレッドに交代した（os/kernel/sched.c）
    bool had = (read_cntkctl() & EVNT_BITS) == EVNT_ON;
    if (!had)
        cpu_event_stream(true);
    uint64_t t0 = read_sysreg(cntpct_el0);
    // 起こすもの: イベントストリーム、ほかのコアの sev（受信など）。先に溜まったイベントを消す（A53 では、アトミック操作
    // の後の wfe がすぐ戻る。交代を試すときのロック（sched_yield_wait）の後もそう）
    __asm__ volatile("sevl\n\twfe\n\twfe" ::: "memory");
    cpu_idle_account(read_sysreg(cntpct_el0) - t0);
    if (!had)
        cpu_event_stream(false);
}

// wfe などで眠った時間を、そのコアの眠っていた時間に足す（top。コア 0 は cpu_idle と同じもの、コア 1〜3 は smp.c）
void cpu_idle_account(uint64_t ticks)
{
    if (cpu_id() == 0)
        idle_count += ticks;
    else
        smp_add_idle(cpu_id(), ticks);
    uint64_t now = read_sysreg(cntpct_el0);     // どの呼び出し元も、眠りから戻ってすぐ呼ぶ
    waitprof_note(WAIT_SLEEP, nullptr, now - ticks, now);
}

// カウントをマイクロ秒に（掛け算であふれないよう、秒とその端数に分けて）
static uint64_t count_to_us(uint64_t count)
{
    uint64_t freq = read_sysreg(cntfrq_el0);
    return count / freq * 1000000 + count % freq * 1000000 / freq;
}

uint64_t timer_idle_us(void)
{
    return count_to_us(idle_count);
}

void timer_handle_irq(void)
{
    // 比較値を一定間隔で進めて、割り込み処理の遅れが累積しないようにする
    uint64_t next = read_sysreg(cntp_cval_el0) + interval;
    write_sysreg(cntp_cval_el0, next);
    ticks++;
    led_tick();
    tryboot_tick();     // 試しの起動の期限（過ぎたらリセットして前のカーネルに戻る）
    watchdog_tick();    // ウォッチドッグに餌をやる（os/kernel/watchdog.c）
    svc_tick();         // 長く戻らないサービスを見つける（os/kernel/svc.c）

    // 受信した文字を拾う（実行中のアプリへの Ctrl-C もここで見つかる）
    uart_poll_rx();
}

uint64_t timer_ticks(void)
{
    return ticks;
}

uint64_t timer_count(void)
{
    return read_sysreg(cntpct_el0);
}

uint64_t timer_freq(void)
{
    return read_sysreg(cntfrq_el0);
}

uint64_t timer_now_us(void)
{
    return count_to_us(read_sysreg(cntpct_el0));
}

void timer_delay_us(uint64_t us)
{
    uint64_t end = timer_now_us() + us;
    // 1 ティックより長く残っている間は眠る（寝過ごしても次のティックで起きる）
    while (timer_now_us() + 1000000 / TIMER_HZ < end)
        cpu_idle();
    while (timer_now_us() < end)
        ;
}
