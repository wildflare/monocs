// サービス: 裏で動き続けるプログラム（HTTP サーバーなど）。カーネルの外に置き、コア 3 で動かす
// （ユーザーと合意、2026-11-06。アプリ用のコアとサービス用のコアを分ける。非対称マルチプロセッシング）。
//
// サービスは C のファイルで、main の代わりに次を持つ（例: services/httpd.c）:
//   int  service_start(int argc, char **argv);  // 始めるとき 1 回（0 で成功）。なくてもよい
//   int  service_poll(void);                     // 繰り返し呼ぶ。待たずに戻り、仕事をしたら 0 以外を返す
//   void service_stop(void);                     // 止めるとき（なくてもよい）
// アプリと同じ OS API（ファイル、TCP、printf など）を使える。
//
// コア 3 は、サービスが 1 つでもある間はサービス用に取っておく（smp_reserve。アプリには 3 コアに見え、
// アプリが終わっても止めない）。コア 3 では、すべてのサービスの service_poll を順に呼び続ける（協調型）。
// どのサービスも仕事をしなかったら wfe で眠る（コア 0 の割り込みのたびに sev で起こす。os/board/rpi3/irq.c）。
// サービスが開いたファイルと TCP の接続は持ち主（svc_owner）を付け、アプリが終わっても閉じない。
// サービスの _Thread_local の変数（2026-12-18）: サービスはみなコア 3 の 1 本のスレッドで動くので、コア 3 の TLS の
// カーネルの分の後ろに、サービスごとに重ならない場所を取る（svc_tls_base。つなぐときに位置が決まる）。初期値は
// service_start の前に 1 回だけコア 3 で写す（apptls_fill）。サービスはスレッドを作れないので、写すのはここだけ
// サービスの関数（service_start・poll・stop）の中で例外が起きたとき、また SVC_LIMIT_SEC 秒たっても戻らない
// ときは、そのサービスだけを止める（2026-12-04。止まったサービスがコア 3 の ssh・HTTP・Wi-Fi の受信まで止め、
// Wi-Fi だけでつないでいると SD カードを直すしかなくなるため）。runner は関数を呼ぶ前に setjmp し（call_guarded）、
// 例外（smp_fault）や、コア 0 のタイマー（svc_tick）がメールボックスで知らせた時間切れ（smp_handle_irq）のとき、
// 例外から戻る先を svc_abort_return にして、runner のループに戻る。ロックを持っている間は後回し（時間切れは
// 次のタイマーで知らせ直す）。止めたサービスは、コア 0 が記録を書いてから片付ける（svc_check）。
// runner そのもの（Wi-Fi の受信など、カーネルの中）で例外が起きたら、コア 3 は待機に戻るので、すべての
// サービスを止めて後始末する（svc_check）。

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "klog.h"
#include "../net/udp_api.h"
#include "../net/capture.h"
#include "svc.h"
#include "qpu.h"
#include "../libc/posix.h"
#include "../libc/pipe_os.h"
#include "../libc/epoll_os.h"
#include "app.h"
#include "../libc/socket_os.h"
#include "../libc/heap.h"
#include "smp.h"
#include "contap.h"
#include "timer.h"
#include "exception.h"
#include "ksym.h"
#include "watchdog.h"
#include "lock.h"
#include "wifi.h"
#include "../fs/vfs.h"
#include "../net/tcp_api.h"
#include "../slimcc/run.h"
#include "../../cc/libslimcc.h"
#include "cpu.h"
#include "apptls.h"
#include "tls.h"

typedef int (*start_fn)(int argc, char **argv);
typedef int (*poll_fn)(void);
typedef void (*stop_fn)(void);

static struct {
    bool used;
    volatile bool active;
    char name[32];
    char path[128];
    SlimccImage *img;
    start_fn start;
    poll_fn poll;
    stop_fn stop;
    int argc;
    char **argv;
    uint64_t busy_ticks;    // service_poll の中にいた時間（cntpct のカウント。top）
    uint64_t polls, work_polls;     // 呼んだ回数、そのうち仕事をした回数（top）
    uint64_t max_ticks;     // いちばん長かった service_poll の 1 回（svc の一覧）
    uint64_t max_out_ticks; // そのうち OS のロックの外の時間がいちばん長かった 1 回（見張りが数える時間）
    volatile int failed;    // 止めた理由（SVC_FAULT・SVC_STUCK）。コア 0 が記録して片付ける
    uint64_t failed_pc;     // 止めたときの番地
    bool has_tls;           // _Thread_local の変数がある（tls はコア 3 の TLS の中の場所と初期値）
    AppTls tls;
} svcs[SVC_MAX];

// 次に読み込むサービスの TLS の変数を置き始める位置（TP から）: 動いているサービスの TLS のいちばん後ろの、
// 64 バイト（memlink が許す境界の上限）にそろえた所。なければカーネルの TLS の後ろ（os/slimcc/run.c）
int64_t svc_tls_base(void)
{
    size_t end = tls_block_size();
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && svcs[i].has_tls && svcs[i].tls.off + svcs[i].tls.size > end)
            end = svcs[i].tls.off + svcs[i].tls.size;
    return (int64_t)((end + 63) & ~(size_t)63);
}

// サービスの関数を見張る（call_guarded・svc_tick・svc_redirect）
#define SVC_LIMIT_SEC 5     // これより長く戻らないサービスは止める
enum { SVC_FAULT = 1, SVC_STUCK = 2 };
static jmp_buf guard_jmp;
static volatile bool guard_on;          // runner がサービスの関数の中にいる
static volatile uint64_t guard_since;   // その関数を呼んだ時刻（cntpct）
static volatile int guard_why;          // 止めた理由
static volatile uint64_t guard_pc;      // 止めたときの番地

// シェル（コア 0）からサービスのコアへの頼みごと
enum { CMD_NONE, CMD_START, CMD_STOP };
static volatile int cmd;
static volatile int cmd_idx;
static volatile int cmd_result;
static volatile bool cmd_done;
static volatile bool runner_on;     // サービスのコアで runner が動いている
static volatile int current;        // サービスのコアで今動いているサービスの番号 + 1
static uint64_t sleeps;             // 眠った回数（top）

int svc_owner(void)
{
    return runner_on && cpu_id() == SVC_CORE ? current : app_owner();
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
    if (cpu_id() != SVC_CORE || !runner_on || !guard_on)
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

// コア 0 のタイマー割り込み（10ms ごと。os/board/rpi3/timer.c）: 時間を過ぎたサービスの関数があれば、コア 3 に
// 知らせる。ロックを持っていて後回しになったときのため、戻るまで毎回知らせる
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
    if (!runner_on || since == 0 || runner_turns != seen) {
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

void svc_tick(void)
{
    check_runner_stuck();
    if (!runner_on || !guard_on || svc_lock_busy())
        return;     // ロックの中の時間は数えない（外したときに時計が進められる）
    uint64_t limit = (uint64_t)SVC_LIMIT_SEC * cpu_counter_hz();
    if (cpu_counter() - guard_since >= limit)
        board_ipi_send(SVC_CORE, SVC_STUCK_MBOX_BIT);
}

// サービス i の関数を呼ぶ（kind 0: start、1: poll、2: stop）。止めたときは svcs[i].failed に理由を入れて -1
static int call_guarded(int i, int kind)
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
    if (kind == 0)
        r = svcs[i].start ? svcs[i].start(svcs[i].argc, svcs[i].argv) : 0;
    else if (kind == 1)
        r = svcs[i].poll();
    else if (svcs[i].stop)
        svcs[i].stop();
    guard_on = false;
    cpu_barrier();
    uint64_t out = cpu_counter() - guard_since;
    if (kind == 1 && out > svcs[i].max_out_ticks)
        svcs[i].max_out_ticks = out;
    return r;
}

// サービスのコアで動き続ける
// サービスのコアは、タイマーのイベントストリーム（os/board/rpi3/timer.c の cpu_event_stream）で、仕事がなくて眠っている
// 間も約 0.85ms ごとに起き、サービスに相手からのデータを見させる。これがないと、次の合図（コア 0 の 10ms ごとの
// タイマー）まで返事が遅れ、ssh の 1 行の往復が 66 → 81ms になった

static void runner(void *arg)
{
    (void)arg;
    malloc_kernel_begin();  // サービスの確保は、アプリの実行中でもカーネル用のヒープから（os/libc/malloc.c）
    cpu_event_stream(true);
    wifi_set_offload(true); // Wi-Fi の受信の仕事もこのコアで（os/board/rpi3/wifi.c。2026-12-03）
    for (;;) {
        if (cmd != CMD_NONE) {
            cpu_barrier();
            int i = cmd_idx;
            current = i + 1;
            if (cmd == CMD_START) {
                if (svcs[i].has_tls)
                    apptls_fill(&svcs[i].tls);  // このコアの TLS に、サービスの _Thread_local の初期値
                int r = call_guarded(i, 0);
                svcs[i].active = r == 0;
                cmd_result = r;
            } else {
                call_guarded(i, 2);
                svcs[i].active = false;
                cmd_result = 0;
            }
            current = 0;
            cpu_barrier();
            cmd = CMD_NONE;
            cmd_done = true;
            cpu_wake_others();
        }
        runner_turns++;
        core0_stall_check();
        bool busy = wifi_core_poll();
        int n = 0;
        for (int i = 0; i < SVC_MAX; i++)
            if (svcs[i].active) {
                n++;
                current = i + 1;
                uint64_t t0 = cpu_counter();
                svcs[i].polls++;
                int r = call_guarded(i, 1);
                if (r != 0) {
                    busy = true;
                    if (r > 0 || !svcs[i].failed)
                        svcs[i].work_polls++;
                }
                uint64_t dt = cpu_counter() - t0;
                svcs[i].busy_ticks += dt;
                if (dt > svcs[i].max_ticks)
                    svcs[i].max_ticks = dt;
                current = 0;
            }
        if (n == 0 && cmd == CMD_NONE) {
            wifi_set_offload(false);
            cpu_event_stream(false);
            return;     // サービスがなくなった: コアを返す
        }
        if (!busy && cmd == CMD_NONE) {
            uint64_t t0 = cpu_counter();
            sleeps++;
            // 溜まったイベントを消してから眠る（sevl で立てて wfe で 1 回消し、次の wfe で眠る）。Cortex-A53 では、
            // アトミック操作（ldaxr・stlxr。サービスの中のロックの取り外しなど）の後の wfe はすぐ戻り（実機で確かめた。
            // tools/perf/wfe.c）、サービスのコアは一度も眠れていなかった（2026-11-16、top で見つけた。1 秒に 36 万回
            // 起き、コア 3 はいつも 99%）。消した直後に届いた合図は取りこぼすが、イベントストリームで 1ms 以内に起きる
            cpu_wait_event_fresh();
            smp_add_idle(SVC_CORE, cpu_counter() - t0);
        }
    }
}

static void free_service(int i)
{
    vfs_close_owner(i + 1);
    socket_close_owner(i + 1);
    pipe_close_owner(i + 1);
    epoll_close_owner(i + 1);
    mman_close_owner(i + 1);
    qpu_close_owner(i + 1);
    tcp_api_close_owner(i + 1);
    udp_api_close_owner(i + 1);
    capture_close_owner(i + 1);
    if (svcs[i].img)
        slimcc_unload_program(svcs[i].img);
    if (svcs[i].argv) {
        for (int k = 0; k < svcs[i].argc; k++)
            free(svcs[i].argv[k]);
        free(svcs[i].argv);
    }
    memset(&svcs[i], 0, sizeof(svcs[i]));
}

// サービスのコアが止まっていたら後始末する。例外で止まっていたら true
static bool reap(void)
{
    if (!runner_on || smp_busy(SVC_CORE))
        return false;
    bool ok = smp_wait(SVC_CORE);
    runner_on = false;
    smp_reserve(SVC_CORE, false);
    if (ok)
        return false;
    printf("svc: the service core stopped by an exception; all services are stopped\n");
    klog_printed("svc: the service core stopped by an exception; all services are stopped");
    contap_close();     // telnet などがつないでいたコンソールの写しも閉じる
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used)
            free_service(i);
    cmd = CMD_NONE;
    return true;
}

// 止めたサービスの記録（dmesg）。番地はサービスの関数名か、カーネルの関数名に直す
static void report_failed(int i)
{
    char where[160] = "";
    uint64_t pc = svcs[i].failed_pc;
    size_t off = 0;
    const char *fn = svcs[i].img ? slimcc_symbol_at(svcs[i].img, (const void *)pc, &off) : nullptr;
    const char *file = nullptr;
    int line = 0;
    if (fn) {
        if (svcs[i].img && slimcc_line_at(svcs[i].img, (const void *)pc, &file, &line) && file)
            snprintf(where, sizeof(where), " at %s+0x%zx (%s:%d)", fn, off, file, line);
        else
            snprintf(where, sizeof(where), " at %s+0x%zx", fn, off);
    } else {
        uint64_t koff = 0;
        const char *why = nullptr;
        const char *kfn = ksym_load(&why) ? ksym_at_off(pc, &koff) : nullptr;
        if (kfn)
            snprintf(where, sizeof(where), " at %s+0x%llx [kernel]", kfn, (unsigned long long)koff);
        else
            snprintf(where, sizeof(where), " at 0x%llx", (unsigned long long)pc);
    }
    if (svcs[i].failed == SVC_STUCK) {
        printf("svc: %s did not return for %d seconds%s; stopped it\n", svcs[i].name, SVC_LIMIT_SEC, where);
        klog_printed("svc: %s did not return for %d seconds%s; stopped it", svcs[i].name, SVC_LIMIT_SEC, where);
    } else {
        printf("svc: %s stopped by an exception%s\n", svcs[i].name, where);
        klog_printed("svc: %s stopped by an exception%s", svcs[i].name, where);
    }
}

void svc_check(void)
{
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && svcs[i].failed && !(cmd != CMD_NONE && cmd_idx == i)) {
            cpu_barrier();
            report_failed(i);
            free_service(i);
        }
    if (runner_on && !smp_busy(SVC_CORE)) {
        wifi_set_offload(false);    // 例外で止まった: Wi-Fi の受信の仕事をコア 0 に戻す
        reap();
    }
}

static bool start_runner(void)
{
    if (runner_on)
        return true;
    if (smp_cores() < SVC_CORE + 1 || smp_busy(SVC_CORE))
        return false;   // コア 3 がないか、アプリが使っている
    smp_reserve(SVC_CORE, true);
    runner_on = true;
    if (!smp_run_reserved(SVC_CORE, runner, nullptr)) {
        runner_on = false;
        smp_reserve(SVC_CORE, false);
        return false;
    }
    return true;
}

// サービスのコアに頼み、終わるのを待つ。結果（失敗・例外なら -1）
static int post(int c, int i)
{
    cmd_idx = i;
    cmd_done = false;
    cpu_barrier();
    cmd = c;
    cpu_wake_others();
    for (;;) {
        if (cmd_done)
            return cmd_result;
        if (!smp_busy(SVC_CORE)) {
            // runner が（サービスがなくなって）戻ったか、例外で止まった
            if (reap())
                return -1;
            if (!start_runner()) {
                cmd = CMD_NONE;
                return -1;
            }
        }
    }
}

static char *copy_string(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    return p ? memcpy(p, s, n) : nullptr;
}

static const char *base_name(const char *path, char *buf, size_t size)
{
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    snprintf(buf, size, "%s", b);
    char *dot = strrchr(buf, '.');
    if (dot && !strcmp(dot, ".c"))
        *dot = '\0';
    return buf;
}

static int find(const char *name)
{
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && !strcmp(svcs[i].name, name))
            return i;
    return -1;
}

int svc_start(const char *path, int argc, char **argv)
{
    svc_check();
    char name[32];
    base_name(path, name, sizeof(name));
    if (find(name) >= 0) {
        printf("svc: %s is already running\n", name);
        return -1;
    }
    int i = 0;
    while (i < SVC_MAX && svcs[i].used)
        i++;
    if (i == SVC_MAX) {
        printf("svc: too many services\n");
        return -1;
    }
    SlimccImage *img = slimcc_load_program(path, true);  // ソース（キャッシュあり）か実行ファイル
    if (!img) {
        klog_printed("svc: cannot load %s (compile error or no such file)", path);
        return -1;
    }
    poll_fn poll = (poll_fn)slimcc_program_symbol(img, "service_poll");
    if (!poll) {
        printf("svc: %s: service_poll() がありません\n", path);
        slimcc_unload_program(img);
        return -1;
    }
    AppTls tls;
    bool has_tls = slimcc_image_tls(img, &tls.init, &tls.init_size, &tls.size, &tls.off);
    if (has_tls && ((int64_t)tls.off < svc_tls_base() || tls.off + tls.size > apptls_limit())) {
        printf("svc: %s: thread-local variables are too large (%zu bytes)\n", path, tls.size);
        slimcc_unload_program(img);
        return -1;
    }
    svcs[i].used = true;
    snprintf(svcs[i].name, sizeof(svcs[i].name), "%s", name);
    snprintf(svcs[i].path, sizeof(svcs[i].path), "%s", path);
    svcs[i].img = img;
    svcs[i].start = (start_fn)slimcc_program_symbol(img, "service_start");
    svcs[i].poll = poll;
    svcs[i].stop = (stop_fn)slimcc_program_symbol(img, "service_stop");
    svcs[i].has_tls = has_tls;
    svcs[i].tls = tls;
    // 引数は、サービスが動いている間とっておく
    svcs[i].argv = calloc(argc + 1, sizeof(char *));
    svcs[i].argc = argc;
    for (int k = 0; k < argc; k++)
        svcs[i].argv[k] = copy_string(argv[k]);
    if (!start_runner()) {
        printf("svc: core %d is not available\n", SVC_CORE);
        free_service(i);
        return -1;
    }
    int r = post(CMD_START, i);
    if (r != 0) {
        if (svcs[i].used) {     // runner ごと例外で止まったときは、もう後始末してある
            if (svcs[i].failed) {
                report_failed(i);
            } else {
                printf("svc: %s: service_start failed (%d)\n", name, r);
                klog_printed("svc: %s: service_start failed (%d)", name, r);
            }
            free_service(i);
        }
        svc_check();
        return -1;
    }
    klog_printf("svc: started %s", path);
    return 0;
}

int svc_stop(const char *name)
{
    svc_check();
    int i = find(name);
    if (i < 0) {
        printf("svc: %s is not running\n", name);
        return -1;
    }
    post(CMD_STOP, i);
    klog_printf("svc: stopped %s", name);
    if (svcs[i].used) {
        if (svcs[i].failed)
            report_failed(i);   // service_stop が戻らなかった・例外
        free_service(i);
    }
    // 最後のサービスなら、runner が戻ってコアが空くのを待つ
    for (int k = 0; k < 1000000 && runner_on && smp_busy(SVC_CORE); k++)
        cpu_wake_others();
    svc_check();
    return 0;
}

// top（os/kernel/sysstat.c）: i 番目の枠のサービスの名前と、service_poll の中にいた時間。枠が空なら false
bool svc_stat(int i, char *name, size_t size, uint64_t *busy_ticks, uint64_t *polls, uint64_t *work_polls)
{
    if (i < 0 || i >= SVC_MAX || !svcs[i].used)
        return false;
    snprintf(name, size, "%s", svcs[i].name);
    *busy_ticks = svcs[i].busy_ticks;
    *polls = svcs[i].polls;
    *work_polls = svcs[i].work_polls;
    return true;
}

uint64_t svc_sleeps(void)
{
    return sleeps;
}

void svc_list(void)
{
    svc_check();
    int n = 0;
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used) {
            uint64_t f = cpu_counter_hz();
            uint64_t us = svcs[i].max_ticks * 1000000 / f, out = svcs[i].max_out_ticks * 1000000 / f;
            printf("  %-12s %s%s (longest poll %llu.%03llu ms, %llu.%03llu ms outside kernel locks)\n", svcs[i].name,
                   svcs[i].path, svcs[i].active ? "" : " (stopped)", (unsigned long long)(us / 1000),
                   (unsigned long long)(us % 1000), (unsigned long long)(out / 1000), (unsigned long long)(out % 1000));
            n++;
        }
    if (!n)
        printf("  (no services)\n");
    printf("app cores: %d%s\n", smp_cores(), runner_on ? " (core 3 runs the services)" : "");
}

void svc_autostart(void)
{
    FILE *f = fopen("/etc/services.txt", "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *argv[16];
        int argc = 0;
        for (char *t = strtok(line, " \t\r\n"); t && argc < 15; t = strtok(nullptr, " \t\r\n"))
            argv[argc++] = t;
        if (argc == 0 || argv[0][0] == '#')
            continue;
        argv[argc] = nullptr;
        printf("svc: starting %s\n", argv[0]);
        svc_start(argv[0], argc, argv);
    }
    fclose(f);
}
