// pthread の待ち方: 知らせの番号を見て、変わるまでコアを眠らせる

#define _GNU_SOURCE
#include "signal_os.h"
#include "../kernel/sched.h"
#include "timer.h"
#include "../kernel/spin.h"
#include "pthread_int.h"

// 待つ・起こす（2026-11-16）: 何かを変えた側は pthr_wake で通し番号（wake_gen）を増やして sev する。待つ側は、条件を
// 見る前に pthr_wake_mark で通し番号を読み、条件が合わなければ pthr_wait_change(印) で眠る。
// pthr_wait_change は、溜まったイベントを消してから（sevl; wfe）、通し番号を ldaxr で見張って wfe する。見張っている
// 番地にほかのコアが書けば、見張りが外れて wfe が起きる（Linux の __cmpwait と同じ）ので、条件を見た後に起こされても
// 取りこぼさない。前は wfe だけで、Cortex-A53 ではアトミック操作の後の wfe がすぐ戻るため（os/kernel/svc.c）、
// 待っているコアはいつも 100% で回っていた（tools/perf/pthwait.c で確かめた）
static atomic_uint wake_gen;

void pthr_wake(void)
{
    atomic_fetch_add_explicit(&wake_gen, 1, memory_order_release);
    cpu_wake_others();
}

unsigned pthr_wake_mark(void)
{
    return atomic_load_explicit(&wake_gen, memory_order_acquire);
}

// 通し番号が mark から変わるまで眠る（割り込み・sev でも起きる。起きたら呼んだ側が条件を見直す）。
// コア 0 なら、届いたシグナルの関数も呼ぶ
void pthr_wait_change(unsigned mark)
{
    if (cpu_id() != 0 && sched_yield_wait())
        return;     // 同じコアのほかのスレッドに交代した（戻ったら呼んだ側が条件を見直す。os/kernel/sched.c）
    unsigned v = cpu_watch32((const volatile uint32_t *)&wake_gen);
    if (v == mark) {
        uint64_t t0 = cpu_counter();
        cpu_wait_event();
        cpu_idle_account(cpu_counter() - t0);     // 眠っていた時間（top）
    } else {
        cpu_unwatch();
    }
    if (cpu_id() == 0)
        signal_point();
}

// 時刻 abstime（clock）を過ぎたか
bool pthr_past(const struct timespec *abstime, int clock)
{
    if (!abstime)
        return false;
    struct timespec now;
    clock_gettime(clock == CLOCK_MONOTONIC ? CLOCK_MONOTONIC : CLOCK_REALTIME, &now);
    return now.tv_sec > abstime->tv_sec || (now.tv_sec == abstime->tv_sec && now.tv_nsec >= abstime->tv_nsec);
}

// 時間切れのある待ち: コア 1〜3 は割り込みで起きない（時間切れに気づけない）ので、待つ間だけタイマーのイベント
// ストリームを入れ、約 0.85ms ごとに起きて時間を見る（前は yield で回り続けていた）。コア 0 はタイマーの割り込み
// （10ms ごと）で起きる
void pthr_wait_timed(const struct timespec *abstime, unsigned mark)
{
    if (abstime && cpu_id() != 0) {
        cpu_event_stream(true);
        pthr_wait_change(mark);
        cpu_event_stream(false);
    } else {
        pthr_wait_change(mark);
    }
}
