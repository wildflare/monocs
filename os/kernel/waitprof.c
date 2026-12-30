// シェルの perf wait: アプリが何を・どこで・合計何秒待ったか（2026-12-28。ユーザーの希望）
//   perf wait [-n TOP] CMD...
// perf record は動いている時間しか見えない（眠っている間は数えない）。ssh の送り込みや DOOM の絵が遅かったのは、
// 計算ではなく待ちだった。
//
// 集める所: 眠る所はどれも cpu_idle・cpu_idle_account（os/board/rpi3/timer.c）を通る。ほかに、ふさがっていた OS の
// ロック（lock.c）、SD カードの読み書き（sdhost.c）、ほかのコアの仕事の終わり（smp_wait）。集めていないときは、
// どれも印を 1 回見るだけ。
//
// 場所は、フレームポインタをたどって「アプリの中の呼び出し元」と「アプリが呼んだ OS の関数」で分ける。眠っては条件を
// 見直すループは、同じ場所で続けて（MERGE_US 以内に）眠り直したものを 1 つの待ちに数える。
//
// 目を覚ました理由（コア 0）: 届いたら起こされる待ちが 10ms ごとのタイマーで終わっていたら、届いたのに気づくのが
// 遅れた疑いがある（tick の欄と、下の注意）。

#define _DEFAULT_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "timer.h"
#include "kshell.h"
#include "ksym.h"
#include "lock.h"
#include "smp.h"
#include "svc.h"
#include "waitprof.h"

#define SITES       512     // 2 の累乗
#define MERGE_US    100
#define STACK_MAX   (8UL << 20)

extern char __tdata_start[];    // カーネルのコード・定数の終わり（linker.ld）

atomic_bool waitprof_on;

static WaitSite *sites;             // ハッシュ表（count と total が 0 の枠は空き）
static bool site_used[SITES];
static atomic_flag table_lock = ATOMIC_FLAG_INIT;
static unsigned lost;               // 表に入りきらなかった待ち
static bool armed, app_seen;        // perf wait の間、アプリが始まった
static uint64_t t_begin, t_end;
static uint64_t slept[SMP_MAX_CORES], job_since[SMP_MAX_CORES], job_total[SMP_MAX_CORES];

// 続いているかもしれない待ち（コアごと）
static struct {
    WaitSite *site;
    uint64_t start_total;           // この待ちで眠った時間
    uint64_t end;
    signed char tick;               // -1 はまだわからない
} open_wait[SMP_MAX_CORES];
static struct { uint64_t at; bool tick; } last_irq;     // コア 0

static bool in_kernel(uint64_t a)
{
    return a >= 0x80000 && a < (uint64_t)__tdata_start;
}

// 今の呼び出し元をたどる（{前の x29, 戻り先} の組。AAPCS64 のフレームレコード）
static void walk(WaitSite *s)
{
    uint64_t base = cpu_frame(), fp = base;
    int nos = 0, napp = 0;
    for (int i = 0; i < 40 && fp && !(fp & 7) && fp - base < STACK_MAX; i++) {
        const uint64_t *rec = (const uint64_t *)fp;
        uint64_t next = rec[0], ret = rec[1];
        if (in_kernel(ret)) {
            if (napp)
                break;              // アプリを呼んだ OS の側（system() の外側など）は見ない
            if (i > 0 && nos < WAIT_OS_CALLS)
                s->os[nos++] = ret; // i == 0 は waitprof_add を呼んだところ
            s->outer = ret;
        } else {
            s->app[napp++] = ret;
            if (napp == WAIT_APP_CALLS)
                break;
        }
        if (next <= fp)
            break;
        fp = next;
    }
    if (!napp)
        s->outer = 0;
}

static bool same_site(const WaitSite *a, const WaitSite *b)
{
    return a->kind == b->kind && a->what == b->what && !memcmp(a->app, b->app, sizeof a->app) &&
           // 同じ行から呼んだ OS の関数は 1 つなので、outer は比べない。アプリの中でなければ、待った所で分ける
           (a->app[0] || a->os[0] == b->os[0]);
}

// 表から探し、なければ足す（割り込みを止めて呼ぶ）
static WaitSite *find_site(const WaitSite *s)
{
    uint64_t h = (uint64_t)s->kind * 31 + (uint64_t)s->what;
    for (int i = 0; i < WAIT_APP_CALLS; i++)
        h = (h ^ s->app[i]) * 0x9E3779B97F4A7C15ull;
    if (!s->app[0])
        h = (h ^ s->os[0]) * 0x9E3779B97F4A7C15ull;
    WaitSite *found = nullptr;
    while (atomic_flag_test_and_set_explicit(&table_lock, memory_order_acquire))
        while (*(volatile unsigned char *)&table_lock)      // 待つ間は読むだけ（spin.h）
            cpu_relax();
    for (unsigned k = 0, i = (unsigned)(h >> 40) & (SITES - 1); k < SITES; k++, i = (i + 1) & (SITES - 1)) {
        if (!site_used[i]) {
            sites[i] = *s;
            site_used[i] = true;
            found = &sites[i];
            break;
        }
        if (same_site(&sites[i], s)) {
            found = &sites[i];
            break;
        }
    }
    if (!found)
        lost++;
    atomic_flag_clear_explicit(&table_lock, memory_order_release);
    return found;
}

// 続いていた待ちが終わった
static void close_wait(int core)
{
    WaitSite *s = open_wait[core].site;
    open_wait[core].site = nullptr;
    if (!s)
        return;
    while (atomic_flag_test_and_set_explicit(&table_lock, memory_order_acquire))
        while (*(volatile unsigned char *)&table_lock)      // 待つ間は読むだけ（spin.h）
            cpu_relax();
    s->count++;
    s->total += open_wait[core].start_total;
    if (open_wait[core].start_total > s->max)
        s->max = open_wait[core].start_total;
    if (core == 0) {
        s->core0++;
        s->by_tick += open_wait[core].tick == 1;
    }
    atomic_flag_clear_explicit(&table_lock, memory_order_release);
}

void waitprof_add(int kind, const void *what, uint64_t t0, uint64_t t1)
{
    int core = cpu_id();
    if (core == SVC_CORE && svc_owner() > 0)
        return;                 // サービス
    WaitSite s = {.kind = kind, .what = what};
    walk(&s);
    uint64_t daif = cpu_irq_save();
    if (atomic_load_explicit(&waitprof_on, memory_order_relaxed)) {
        WaitSite *site = find_site(&s);
        // 眠った長さから逆算した t0 は、前の待ちの終わりより少し前になることがある（符号つきで比べる）
        if (site != open_wait[core].site || (int64_t)(t0 - open_wait[core].end) > (int64_t)(timer_freq() / 1000000 * MERGE_US)) {
            close_wait(core);
            open_wait[core].site = site;
            open_wait[core].start_total = 0;
        }
        open_wait[core].start_total += t1 - t0;
        open_wait[core].end = t1;
        open_wait[core].tick = core == 0 && last_irq.at >= t0 ? last_irq.tick : -1;
        slept[core] += t1 - t0;
    }
    cpu_irq_restore(daif);
}

// 割り込みを止めて眠ったときは、眠りの記録の後に割り込みを受ける
void waitprof_wake(bool tick_only)
{
    if (cpu_id() != 0)
        return;
    last_irq.at = cpu_counter();
    last_irq.tick = tick_only;
    if (open_wait[0].site && open_wait[0].tick < 0 && last_irq.at - open_wait[0].end < timer_freq() / 1000000 * MERGE_US)
        open_wait[0].tick = tick_only;
}

void waitprof_job(bool begin)
{
    int core = cpu_id();
    if (!atomic_load(&waitprof_on))
        return;
    uint64_t now = cpu_counter();
    if (!begin && job_since[core])
        job_total[core] += now - job_since[core];
    job_since[core] = begin ? now : 0;
}

void waitprof_app_begin(void)
{
    if (!armed || app_seen)
        return;
    app_seen = true;
    memset(open_wait, 0, sizeof open_wait);
    last_irq.at = 0;
    t_begin = cpu_counter();
    atomic_store(&waitprof_on, true);
}

void waitprof_app_end(void)
{
    if (!atomic_load(&waitprof_on))
        return;
    uint64_t daif = cpu_irq_save();
    t_end = cpu_counter();
    for (int c = 0; c < SMP_MAX_CORES; c++) {       // ほかのコアの仕事は、app_call が止めている
        close_wait(c);
        if (job_since[c])
            job_total[c] += t_end - job_since[c];
        job_since[c] = 0;
    }
    atomic_store(&waitprof_on, false);
    cpu_irq_restore(daif);
}

WaitSite *waitprof_sites(int *n)
{
    *n = armed && sites ? SITES : 0;
    return sites;
}

// ---- 表示 ----

static double ms_of(uint64_t ticks)
{
    return (double)ticks * 1000 / (double)timer_freq();
}

static int cmp_site(const void *a, const void *b)
{
    const WaitSite *x = a, *y = b;
    return x->total < y->total ? 1 : x->total > y->total ? -1 : 0;
}

// 待つための部品（どの待ちでも通るので、「何を待ったか」には出さない）
static bool is_plumbing(const char *name)
{
    static const char *const names[] = {
        "waitprof_add", "cpu_idle", "cpu_idle_account", "cpu_wait", "cpu_sleep_until", "sleep_until_count", "sleep_other_core", "take",
        "klock_acquire", "pthr_wait_change", "pthr_wait_timed", "wait_step", "sock_wait_more", "uart_wait_input",
        "ttydev_wait_input", "wait_input", "sd_rw", "__retarget_lock_acquire_recursive", "__retarget_lock_acquire",
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (!strcmp(name, names[i]))
            return true;
    return false;
}

static const char *os_name(uint64_t ret, bool have_k)
{
    const char *n = ret && have_k ? ksym_at(ret - 4) : nullptr;
    return n;
}

// 時間を決めて眠る関数（タイマーで終わって当たり前）
static bool is_sleep(const char *name)
{
    return name && (strstr(name, "sleep") || strstr(name, "delay") || !strcmp(name, "pause"));
}

static void where_text(const WaitSite *s, bool have_k, char *buf, size_t size)
{
    size_t len = 0;
    buf[0] = 0;
#define PUT(...) do { if (len < size) len += (size_t)snprintf(buf + len, size - len, __VA_ARGS__); } while (0)
    const char *outer = os_name(s->outer, have_k), *inner = nullptr;
    for (int i = 0; i < WAIT_OS_CALLS && s->os[i] && !inner; i++) {
        const char *n = os_name(s->os[i], have_k);
        if (n && !is_plumbing(n))
            inner = n;
    }
    if (s->kind == WAIT_LOCK)
        PUT("[lock %s] ", lock_name(s->what));
    else if (s->kind != WAIT_SLEEP)
        PUT(s->kind == WAIT_SD_READ ? "[SD card read] " : "[SD card write] ");
    if (outer)
        PUT("%s", outer);
    else if (s->outer)
        PUT("%#llx", (unsigned long long)s->outer);
    if (s->kind == WAIT_SLEEP && inner && (!outer || strcmp(inner, outer)))
        PUT(outer ? " (%s)" : "%s", inner);
    for (int i = 0; i < WAIT_APP_CALLS && s->app[i]; i++) {
        if (s->app_names[i])
            PUT(" <- %s", s->app_names[i]);
        else
            PUT(" <- %#llx", (unsigned long long)s->app[i]);
    }
#undef PUT
}

static bool same_text(const char *a, const char *b)
{
    return a == b || (a && b && !strcmp(a, b));
}

// 名前と行まで同じものを 1 つにまとめる（コンパイラがループを展開すると、同じ行の呼び出しが 2 か所になる）。数を返す
static int merge_sites(bool have_k)
{
    int n = 0;
    for (int i = 0; i < SITES; i++) {
        if (!site_used[i] || !sites[i].count)
            continue;
        const WaitSite s = sites[i];
        int k = 0;
        for (; k < n; k++) {
            WaitSite *d = &sites[k];
            bool same = d->kind == s.kind && d->what == s.what && s.app[0] &&
                        same_text(os_name(d->outer, have_k), os_name(s.outer, have_k));
            for (int c = 0; c < WAIT_APP_CALLS && same; c++)
                same = s.app[c] == d->app[c] || (s.app_names[c] && same_text(s.app_names[c], d->app_names[c]));
            if (same) {
                d->total += s.total;
                d->count += s.count;
                d->core0 += s.core0;
                d->by_tick += s.by_tick;
                d->max = s.max > d->max ? s.max : d->max;
                break;
            }
        }
        if (k == n)
            sites[n++] = s;
    }
    return n;
}

static void print_report(int top)
{
    const char *why = nullptr;
    bool have_k = ksym_load(&why), late = false;
    double all = ms_of(t_end - t_begin);
    fprintf(stderr, "\nperf wait: %.3f s while the app ran\n", all / 1000);
    if (!have_k)
        fprintf(stderr, "  (kernel functions are not shown: %s)\n", why);
    for (int c = 0; c < SMP_MAX_CORES; c++) {
        double busy = c ? ms_of(job_total[c]) : all;
        if (busy > 0)
            fprintf(stderr, "  core %d: waited %.1f ms of %.1f ms (%.0f%%)\n", c, ms_of(slept[c]), busy, 100 * ms_of(slept[c]) / busy);
    }
    int n = merge_sites(have_k);
    qsort(sites, (size_t)n, sizeof *sites, cmp_site);
    if (n)
        fprintf(stderr, "  %10s %6s %7s %9s %9s %5s  where\n", "total ms", "%", "times", "avg ms", "max ms", "tick");
    for (int i = 0; i < n && i < top; i++) {
        const WaitSite *s = &sites[i];
        char where[320], tick[8] = "";
        where_text(s, have_k, where, sizeof where);
        double total = ms_of(s->total);
        if (s->kind == WAIT_SLEEP && s->core0)
            snprintf(tick, sizeof tick, "%u%%", 100 * s->by_tick / s->core0);
        // 時間を決めた眠りでないのに、半分以上がタイマーで終わっている
        bool mark = s->kind == WAIT_SLEEP && s->core0 >= 5 && s->by_tick * 2 >= s->core0 && !is_sleep(os_name(s->outer, have_k));
        late |= mark;
        fprintf(stderr, "  %10.1f %5.1f%% %7u %9.3f %9.3f %4s%s  %s\n", total, 100 * total / all, s->count,
                total / s->count, ms_of(s->max), tick, mark ? "!" : " ", where);
    }
    if (n > top)
        fprintf(stderr, "  ... %d more (-n で増やす)\n", n - top);
    if (lost)
        fprintf(stderr, "  (%u waits did not fit in the table)\n", lost);
    if (late)
        fprintf(stderr, "  !: 10ms ごとのタイマーで目を覚まして終わった待ちが多い。届いたのに気づくのが遅れたか、時間切れ（poll など）\n");
}

int cmd_perf_wait(int argc, char **argv)
{
    int i = 2, top = 15;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "-n") || i + 1 >= argc || (top = atoi(argv[++i])) < 1)
            break;
    }
    if (i >= argc || argv[i][0] == '-') {
        fprintf(stderr, "usage: perf wait [-n TOP] COMMAND [ARGS...]\n");
        return 2;
    }
    if (armed) {
        fprintf(stderr, "perf wait: already running\n");
        return 1;
    }
    sites = calloc(SITES, sizeof *sites);
    if (!sites) {
        fprintf(stderr, "perf wait: out of memory\n");
        return 1;
    }
    memset(site_used, 0, sizeof site_used);
    memset(slept, 0, sizeof slept);
    memset(job_since, 0, sizeof job_since);
    memset(job_total, 0, sizeof job_total);
    lost = 0;
    app_seen = false;
    armed = true;
    int status = kshell_run_argv(argc - i, argv + i);
    if (app_seen)
        print_report(top);
    else
        fprintf(stderr, "perf wait: '%s' did not run a program\n", argv[i]);
    armed = false;
    free(sites);
    sites = nullptr;
    return status;
}
