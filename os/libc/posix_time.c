// 時刻と待ちの関数: tm_gmtoff・tm_zone の付いた localtime など、clock_gettime・clock_settime、nanosleep・usleep

#define _GNU_SOURCE
#include <errno.h>
#include <sys/time.h>
#include "../kernel/clock.h"
#include "posix.h"
#include "timer.h"
#include "../kernel/sched.h"
#include "cpu.h"
#include "posix_int.h"

// ---- struct tm の tm_gmtoff・tm_zone（2026-11-20） ----
// アプリの struct tm は glibc と同じく tm_gmtoff・tm_zone を持つ（cc/slimcc_headers/include/time.h）。picolibc の
// localtime などは先頭の 9 個しか書かないので、アプリにはここの版を渡す（OS API の表で差し替える）。カーネルの
// GCC 版は picolibc の小さい struct tm を見るので、ここは自前の形 AppTm で書く（先頭は struct tm と同じ）
extern char *const tzname[2];
static int sleep_until_count(uint64_t end);

// 地方時の tm（t の時刻）に、UTC からのずれと時間帯の名前を入れる
static void fill_local_zone(AppTm *tm, time_t t)
{
    AppTm u = *tm;
    time_t as_utc = timegm((struct tm *)&u);
    tm->gmtoff = (long)(as_utc - t);
    tm->zone = tzname[tm->f[8] > 0];
}

AppTm *app_localtime_r(const time_t *t, AppTm *out)
{
    if (!localtime_r(t, (struct tm *)out))
        return nullptr;
    fill_local_zone(out, *t);
    return out;
}

AppTm *app_localtime(const time_t *t)
{
    static AppTm buf;
    return app_localtime_r(t, &buf);
}

AppTm *app_gmtime_r(const time_t *t, AppTm *out)
{
    if (!gmtime_r(t, (struct tm *)out))
        return nullptr;
    out->gmtoff = 0;
    out->zone = "GMT";      // glibc と同じ
    return out;
}

AppTm *app_gmtime(const time_t *t)
{
    static AppTm buf;
    return app_gmtime_r(t, &buf);
}

// mktime・timegm は tm を正規化して書き直すので、ずれと名前も書き直す（glibc と同じ）
time_t app_mktime(AppTm *tm)
{
    time_t t = mktime((struct tm *)tm);
    if (t != (time_t)-1)
        fill_local_zone(tm, t);
    return t;
}

time_t app_timegm(AppTm *tm)
{
    time_t t = timegm((struct tm *)tm);
    tm->gmtoff = 0;
    tm->zone = "GMT";
    return t;
}

// 細かい時計（CNTPCT_EL0。実機 19.2MHz = 52ns 刻み）とナノ秒の変換（2026-12-03。前の CLOCK_MONOTONIC はマイクロ秒刻み）
static uint64_t ns_of_count(uint64_t c)
{
    uint64_t f = timer_freq();
    return c / f * 1000000000ull + c % f * 1000000000ull / f;
}

static uint64_t count_of_ns(uint64_t ns)     // 切り上げ（早く起きないように）
{
    uint64_t f = timer_freq();
    return ns / 1000000000ull * f + (ns % 1000000000ull * f + 999999999ull) / 1000000000ull;
}

static bool clock_is_monotonic(clockid_t id)
{
    return id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_RAW || id == CLOCK_MONOTONIC_COARSE;
}

int clock_gettime(clockid_t clock_id, struct timespec *tp)
{
    if (clock_id == CLOCK_REALTIME) {
        struct timeval tv;
        gettimeofday(&tv, nullptr);     // os/libc/syscalls.c（RTC がないので起動を 2026-01-01 とする）
        tp->tv_sec = tv.tv_sec;
        tp->tv_nsec = tv.tv_usec * 1000;
        return 0;
    }
    if (!clock_is_monotonic(clock_id)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t ns = ns_of_count(timer_count());
    tp->tv_sec = (time_t)(ns / 1000000000ull);
    tp->tv_nsec = (long)(ns % 1000000000ull);
    return 0;
}

// 刻みの細かさ: CLOCK_MONOTONIC は時計の 1 刻み（実機 53ns に切り上げ）、CLOCK_REALTIME はマイクロ秒（gettimeofday）
int clock_getres(clockid_t clock_id, struct timespec *res)
{
    long ns;
    if (clock_is_monotonic(clock_id))
        ns = (long)((1000000000ull + timer_freq() - 1) / timer_freq());
    else if (clock_id == CLOCK_REALTIME)
        ns = 1000;
    else {
        errno = EINVAL;
        return -1;
    }
    if (res)
        *res = (struct timespec){0, ns};
    return 0;
}

// 日時を設定する（os/kernel/clock.c。CLOCK_REALTIME だけ。権限はない（単一特権））
int clock_settime(clockid_t clock_id, const struct timespec *tp)
{
    if (clock_id != CLOCK_REALTIME || tp->tv_nsec < 0 || tp->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }
    clock_set((int64_t)tp->tv_sec * 1000000 + tp->tv_nsec / 1000);
    return 0;
}

int settimeofday(const struct timeval *tv, const struct timezone *tz)
{
    (void)tz;
    if (tv)
        clock_set((int64_t)tv->tv_sec * 1000000 + tv->tv_usec);
    return 0;
}

// usleep: nanosleep と同じ道（コア 1〜3 でも眠る。シグナルの関数が呼ばれたら EINTR。Linux と同じ。2026-12-04。
// 前は timer_delay_us で、スレッドの中では回り続けた）
int usleep(useconds_t us)
{
    uint64_t f = timer_freq();
    uint64_t end = timer_count() + (uint64_t)us / 1000000 * f + (uint64_t)us % 1000000 * f / 1000000;
    if (sleep_until_count(end)) {
        errno = EINTR;
        return -1;
    }
    return 0;
}

// 時計の値 end（timer_count）まで待つ。0 か、シグナルの関数が呼ばれたら EINTR（Linux と同じ。os/libc/signal.c）。
// 1 ティック（10ms）より長く残っていれば、次の割り込みまで眠る（cpu_idle がシグナルを渡す。コア 1〜3 では
// 何もしないので回る）。残りは時計を見て回る（起きる時刻の精度のため。2026-12-03 から時計の刻みで。前はマイクロ秒）
// コア 1〜3（pthread のスレッドなど）は割り込みが来ないので、cpu_idle では眠れない。タイマーのイベントストリーム
// （約 0.85ms ごとに wfe を起こす）を入れて wfe で眠る（2026-12-04。前は回り続けて、sleep(3600) のスレッドが
// コアを 1 つ使い続けた）。止める合図（メールボックスの割り込み）でも起きる。サービスのコアはもとから入っている
static int sleep_other_core(uint64_t end)
{
    bool had = cpu_event_stream_on();
    if (!had)
        cpu_event_stream(true);
    cpu_clear_events();     // 溜まったイベントを消す
    for (uint64_t t0 = timer_count(); t0 + timer_freq() / 1000 < end;) {
        if (sched_yield_wait()) {       // 同じコアのほかのスレッドに交代した（os/kernel/sched.c）
            t0 = timer_count();
            continue;
        }
        cpu_wait_event_fresh();
        uint64_t t1 = timer_count();
        cpu_idle_account(t1 - t0);      // 起きるたびに足す（眠ったまま止められても、それまでの分は top・time に出る）
        t0 = t1;
    }
    if (!had)
        cpu_event_stream(false);
    while (timer_count() < end)
        ;
    return 0;
}

static int sleep_until_count(uint64_t end)
{
    uint32_t sigs = signal_delivered();
    uint64_t tick = timer_freq() / TIMER_HZ;
    if (cpu_id() != 0)
        return sleep_other_core(end);
    for (;;) {
        uint64_t now = timer_count();
        if (now >= end)
            return 0;
        if (end - now > tick)
            cpu_idle();
        else
            while (timer_count() < end)
                ;
        if (signal_delivered() != sigs)
            return EINTR;
    }
}

static bool timespec_ok(const struct timespec *t)
{
    return t->tv_nsec >= 0 && t->tv_nsec < 1000000000L;
}

static uint64_t timespec_ns(const struct timespec *t)
{
    return (uint64_t)t->tv_sec * 1000000000ull + (uint64_t)t->tv_nsec;
}

// 残りの時間を rem に
static void set_rem(struct timespec *rem, uint64_t end)
{
    if (!rem)
        return;
    uint64_t now = timer_count();
    uint64_t left = now < end ? ns_of_count(end - now) : 0;
    *rem = (struct timespec){(time_t)(left / 1000000000ull), (long)(left % 1000000000ull)};
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (req->tv_sec < 0 || !timespec_ok(req)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t end = timer_count() + count_of_ns(timespec_ns(req));
    if (sleep_until_count(end)) {
        set_rem(rem, end);
        errno = EINTR;
        return -1;
    }
    if (rem)
        *rem = (struct timespec){0};
    return 0;
}

// clock_nanosleep（2026-12-03。POSIX。cyclictest などが TIMER_ABSTIME で決まった時刻まで眠るのに使う）。
// 戻り値は誤りの番号（errno は変えない。POSIX と同じ）。CLOCK_MONOTONIC と CLOCK_REALTIME
int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec *req, struct timespec *rem)
{
    if (!timespec_ok(req))
        return EINVAL;
    if (!clock_is_monotonic(clock_id) && clock_id != CLOCK_REALTIME)
        return clock_id == CLOCK_PROCESS_CPUTIME_ID ? ENOTSUP : EINVAL;
    uint64_t now = timer_count(), end;
    if (flags & TIMER_ABSTIME) {
        if (req->tv_sec < 0)
            return 0;               // もう過ぎている
        if (clock_is_monotonic(clock_id)) {
            end = count_of_ns(timespec_ns(req));    // CLOCK_MONOTONIC は時計の値そのもの（ns_of_count）
        } else {
            struct timespec cur;    // CLOCK_REALTIME: 今の日時との差
            clock_gettime(CLOCK_REALTIME, &cur);
            now = timer_count();
            uint64_t want = timespec_ns(req), have = timespec_ns(&cur);
            end = want <= have ? now : now + count_of_ns(want - have);
        }
    } else {
        if (req->tv_sec < 0)
            return EINVAL;
        end = now + count_of_ns(timespec_ns(req));
    }
    int e = sleep_until_count(end);
    if (e && !(flags & TIMER_ABSTIME))
        set_rem(rem, end);
    return e;
}
