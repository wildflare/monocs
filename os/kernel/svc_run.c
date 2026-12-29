// サービスのコア（コア 3）の側: サービスの関数を順に呼び続ける runner と、戻らない・例外で止まったサービスの見張り。
// 作りは svc.c の頭

#include <setjmp.h>
#include "board.h"
#include "svc_int.h"
#include "smp.h"
#include "app.h"
#include "exception.h"
#include "lock.h"
#include "watchdog.h"
#include "wifi.h"
#include "timer.h"
#include "tls.h"
#include "cpu.h"
#include "../libc/heap.h"
#include "../net/net.h"
#include "../fs/vfs.h"
#include "../fs/writeback.h"

Service svcs[SVC_MAX];

// サービスの関数を見張る（call_guarded・svc_tick・svc_redirect）
static jmp_buf guard_jmp;
static volatile bool guard_on;          // runner がサービスの関数の中にいる
static volatile uint64_t guard_since;   // その関数を呼んだ時刻（cntpct）
static volatile int guard_why;          // 止めた理由
static volatile uint64_t guard_pc;      // 止めたときの番地

volatile int svc_cmd;
volatile int svc_cmd_idx;
volatile int svc_cmd_result;
volatile bool svc_cmd_done;
volatile bool svc_runner_on;     // サービスのコアで runner が動いている

static volatile int current;        // サービスのコアで今動いているサービスの番号 + 1
static uint64_t sleeps;             // 眠った回数（top）

int svc_owner(void)
{
    return svc_runner_on && cpu_id() == SVC_CORE ? current : app_owner();
}

// 例外から戻る先（svc_redirect が ELR に書く）。ロックを外して call_guarded の setjmp へ
[[noreturn]] static void svc_abort_return(void)
{
    lock_release_all(SVC_CORE);
    longjmp(guard_jmp, 1);
}

// コア 3 の例外・メールボックスの割り込みから（os/kernel/smp.c）。サービスの関数の中なら、戻る先を
// svc_abort_return にして true。why が SVC_STUCK なら、本当に時間を過ぎているときだけ（前の呼び出しへの
// 知らせが遅れて届いたのを、次の呼び出しに当てない）
bool svc_redirect(uint64_t *elr, int why)
{
    if (cpu_id() != SVC_CORE || !svc_runner_on || !guard_on)
        return false;
    uint64_t limit = (uint64_t)SVC_LIMIT_SEC * cpu_counter_hz();
    if (why == SVC_STUCK && (svc_lock_busy() || cpu_counter() - guard_since < limit))
        return false;   // ロックを待っている・持っている間は止めない（知らせが届く前に取りに行ったとき）
    guard_why = why;
    guard_pc = *elr;
    guard_on = false;   // 続けて届いた 2 つ目の合図で、止めた場所を書き直さない（2026-12-23。混んだ QEMU で見つけた）
    *elr = (uint64_t)svc_abort_return;
    return true;
}

// コア 3 が OS のロックを待つ・持っていた時間を、見張りの時計から外す（os/kernel/lock.c。コア 3 から呼ぶ）
void svc_guard_exclude(uint64_t ticks)
{
    if (guard_on)
        guard_since += ticks;
}

// サービスのコアが 1 周もしないまま（ロックを待ち続けているなど。ロックの中と待ちは上の見張りが数えない）長くたったら、
// 記録を残し、最後は再起動する（2026-12-23。SD カードの読み書きで止まったとき、ping には答えるのに ssh・HTTP が使えず、
// 電源の入れ直しで記録も消えた）。書き出しが 20 秒近くかかることはあるので、長めに待つ
#define STUCK_TELL_SEC  15
#define STUCK_RESET_SEC 120

static volatile uint32_t runner_turns;  // runner が回った数

static void check_runner_stuck(void)
{
    static uint32_t seen;
    static uint64_t since;
    static bool told;
    uint64_t now = cpu_counter();
    if (!svc_runner_on || since == 0 || runner_turns != seen) {
        seen = runner_turns;
        since = now;
        told = false;
        return;
    }
    uint64_t sec = (now - since) / cpu_counter_hz();
    if (!told && sec >= STUCK_TELL_SEC) {
        told = true;
        services_stuck_note(STUCK_TELL_SEC);
    }
    if (sec >= STUCK_RESET_SEC && watchdog_enabled()) {
        services_stuck_note(STUCK_RESET_SEC);
        kernel_halt("services stuck");
    }
}

// コア 0 のタイマー割り込み（10ms ごと。os/board/rpi3/timer.c）: 時間を過ぎたサービスの関数があれば、コア 3 に
// 知らせる。ロックを持っていて後回しになったときのため、戻るまで毎回知らせる
void svc_tick(void)
{
    check_runner_stuck();
    if (!svc_runner_on || !guard_on || svc_lock_busy())
        return;     // ロックの中の時間は数えない（外したときに時計が進められる）
    uint64_t limit = (uint64_t)SVC_LIMIT_SEC * cpu_counter_hz();
    if (cpu_counter() - guard_since >= limit)
        board_ipi_send(SVC_CORE, SVC_STUCK_MBOX_BIT);
}

enum call { CALL_START, CALL_POLL, CALL_STOP };

// サービス i の関数を呼ぶ（kind は CALL_START・CALL_POLL・CALL_STOP）。止めたときは svcs[i].failed に理由を入れて -1
static int call_guarded(int i, enum call kind)
{
    if (setjmp(guard_jmp)) {
        guard_on = false;
        svc_lock_forget();
        cpu_irq_on();   // 割り込みを止めたところで例外になっていても戻す
        malloc_kernel_reset();      // malloc_kernel_begin の中で止めたときのため、深さを戻す
        malloc_kernel_begin();
        svcs[i].failed_pc = guard_pc;
        cpu_barrier();
        svcs[i].failed = guard_why;
        svcs[i].active = false;
        return -1;
    }
    guard_since = cpu_counter();
    cpu_barrier();
    guard_on = true;
    int r = 0;
    switch (kind) {
    case CALL_START:
        r = svcs[i].start ? svcs[i].start(svcs[i].argc, svcs[i].argv) : 0;
        break;
    case CALL_POLL:
        r = svcs[i].poll();
        break;
    case CALL_STOP:
        if (svcs[i].stop)
            svcs[i].stop();
        break;
    }
    guard_on = false;
    cpu_barrier();
    uint64_t out = cpu_counter() - guard_since;
    if (kind == CALL_POLL && out > svcs[i].max_out_ticks)
        svcs[i].max_out_ticks = out;
    return r;
}

// シェル（コア 0）の頼みごとを 1 つ片付ける
static void do_command(void)
{
    cpu_barrier();
    int i = svc_cmd_idx;
    current = i + 1;
    if (svc_cmd == CMD_START) {
        if (svcs[i].has_tls)
            apptls_fill(&svcs[i].tls);  // このコアの TLS に、サービスの _Thread_local の初期値
        svc_cmd_result = call_guarded(i, CALL_START);
        svcs[i].active = svc_cmd_result == 0;
    } else {
        call_guarded(i, CALL_STOP);
        svcs[i].active = false;
        svc_cmd_result = 0;
    }
    current = 0;
    cpu_barrier();
    svc_cmd = CMD_NONE;
    svc_cmd_done = true;
    cpu_wake_others();
}

// サービス i の service_poll を 1 回呼び、時間を数える。仕事をしたら（止めたときも）true
static bool poll_service(int i)
{
    current = i + 1;
    uint64_t t0 = cpu_counter();
    svcs[i].polls++;
    int r = call_guarded(i, CALL_POLL);
    if (r > 0 || (r < 0 && !svcs[i].failed))
        svcs[i].work_polls++;
    uint64_t dt = cpu_counter() - t0;
    svcs[i].busy_ticks += dt;
    if (dt > svcs[i].max_ticks)
        svcs[i].max_ticks = dt;
    current = 0;
    return r != 0;
}

// サービスのコアで動き続ける。
// タイマーのイベントストリーム（os/board/rpi3/timer.c の cpu_event_stream）で、仕事がなくて眠っている
// 間も約 0.85ms ごとに起き、サービスに相手からのデータを見させる。これがないと、次の合図（コア 0 の 10ms ごとの
// タイマー）まで返事が遅れ、ssh の 1 行の往復が 66 → 81ms になった
void svc_runner(void *arg)
{
    (void)arg;
    malloc_kernel_begin();  // サービスの確保は、アプリの実行中でもカーネル用のヒープから（os/libc/malloc.c）
    cpu_event_stream(true);
    wifi_set_offload(true); // Wi-Fi の受信の仕事もこのコアで（os/board/rpi3/wifi.c。2026-12-03）
    atomic_store(&diskio_worker, true);     // SD カードへの書き出しも（os/fs/writeback.c。2026-12-29）
    for (;;) {
        if (svc_cmd != CMD_NONE)
            do_command();
        runner_turns++;
        core0_stall_check();
        net_core_poll();
        bool busy = wifi_core_poll();
        busy |= vfs_writeback_poll();
        int n = 0;
        for (int i = 0; i < SVC_MAX; i++)
            if (svcs[i].active) {
                n++;
                busy |= poll_service(i);
            }
        if (n == 0 && svc_cmd == CMD_NONE) {
            wifi_set_offload(false);
            atomic_store(&diskio_worker, false);    // 途中のものは、次にファイルを触った人・シェルが書く
            cpu_event_stream(false);
            return;     // サービスがなくなった: コアを返す
        }
        if (!busy && svc_cmd == CMD_NONE) {
            uint64_t t0 = cpu_counter();
            sleeps++;
            cpu_event_stream(true);     // サービスが短い眠り（cpu_sleep_until）の途中で止められた後でも、いつもの間隔に
            // 溜まったイベントを消してから眠る（sevl で立てて wfe で 1 回消し、次の wfe で眠る）。Cortex-A53 では、
            // アトミック操作（ldaxr・stlxr。サービスの中のロックの取り外しなど）の後の wfe はすぐ戻り（実機で確かめた。
            // tools/perf/wfe.c）、サービスのコアは一度も眠れていなかった（2026-11-16、top で見つけた。1 秒に 36 万回
            // 起き、コア 3 はいつも 99%）。消した直後に届いた合図は取りこぼすが、イベントストリームで 1ms 以内に起きる
            cpu_wait_event_fresh();
            smp_add_idle(SVC_CORE, cpu_counter() - t0);
        }
    }
}

uint64_t svc_sleeps(void)
{
    return sleeps;
}
