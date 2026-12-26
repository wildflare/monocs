// 起きる時刻の遅れを測る（Linux の cyclictest と同じ考え方。2026-12-03）。Monocs と Linux で同じソースを動かして比べる。
//
// 決まった間隔（-i）ごとの時刻 next を決め、clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, next) で眠り、
// 起きた時刻 now を読む。遅れ = now - next。これを -l 回（か -D 秒）くり返し、最小・平均・最大と分布を出す。
// -b では眠らずに時計を見て回る（眠る仕組みを通さない、割り込みなどに取られた時間だけの遅れ）。
//
//   latency [-i US] [-l N | -D SEC] [-t N] [-p PRIO] [-m] [-b] [-a CPU] [-H US] [-h] [-e US] [-q]
//     -i US    間隔（マイクロ秒。既定 1000）
//     -l N     くり返す回数（既定 10000）。-D SEC なら秒で
//     -t N     測るスレッドの数（既定 0: main のスレッドで測る）。Monocs ではスレッドごとに空いたコアを 1 つ
//     -p PRIO  SCHED_FIFO の優先度（Linux の cyclictest -p と同じ。Monocs では受け付けるだけ）
//     -m       mlockall（Linux。Monocs では何もしない）
//     -b       眠らずに回って待つ
//     -a CPU   スレッド k を CPU + k に固定する（Linux だけ。Monocs ではスレッドはいつも自分のコアを持つ）
//     -H US    分布の範囲（既定 1000。それより大きい遅れは「範囲の外」に数える）
//     -h       分布を 1 マイクロ秒ごとに出す（0 の行は出さない）
//     -e US    遅れが US 以上だった回を、時刻（CLOCK_MONOTONIC。Monocs では dmesg と同じ、起動からの秒）と一緒に出す（スレッドごとに 1000 回まで）
//     -q       途中の表示をしない（Monocs では表示しない。Linux でも同じ形にするため既定で何も出さない）
//
// POSIX の関数だけで書く（Linux の -a だけ __linux__ のとき）。Linux: gcc -O2 -o latency latency.c -lpthread
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int id;
    pthread_t th;
    uint64_t count, overruns;
    int64_t min, max, sum;      // ナノ秒
    uint64_t max_at;            // 最大になった回（0 から）
    uint64_t *hist;             // マイクロ秒ごと。[hist_us] は範囲の外
    int setprio_err;
    struct { int64_t at, lat; } ev[1000];       // -e の回（at は時刻のナノ秒）
    int nev;
} Stat;

static long interval_us = 1000, hist_us = 1000, event_us;
static uint64_t loops = 10000;
static double duration;
static int prio = -1, busy, cpu_base = -1;

static int64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static struct timespec ts_of(int64_t ns)
{
    return (struct timespec){(time_t)(ns / 1000000000), (long)(ns % 1000000000)};
}

static void *measure(void *arg)
{
    Stat *s = arg;
    if (prio > 0) {
        struct sched_param sp = {.sched_priority = prio};
        s->setprio_err = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }
#ifdef __linux__
    if (cpu_base >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(cpu_base + s->id, &set);
        pthread_setaffinity_np(pthread_self(), sizeof set, &set);
    }
#endif
    int64_t step = (int64_t)interval_us * 1000;
    uint64_t n = loops;
    if (duration > 0)
        n = (uint64_t)(duration * 1e6 / interval_us);
    s->min = INT64_MAX;
    if (event_us) {
        printf("  T%d starts at %.3f s\n", s->id, now_ns() / 1e9);
        fflush(stdout);
    }
    int64_t next = now_ns() + step;
    for (uint64_t k = 0; k < n; k++) {
        int64_t now;
        if (busy) {
            while ((now = now_ns()) < next)
                ;
        } else {
            struct timespec t = ts_of(next);
            int e;
            while ((e = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL)) == EINTR)
                ;
            if (e) {
                fprintf(stderr, "latency: clock_nanosleep: %s\n", strerror(e));
                exit(2);
            }
            now = now_ns();
        }
        int64_t lat = now - next;
        if (lat < s->min)
            s->min = lat;
        if (lat > s->max) {
            s->max = lat;
            s->max_at = k;
        }
        if (event_us && lat >= event_us * 1000 && s->nev < 1000) {
            s->ev[s->nev].at = next;
            s->ev[s->nev++].lat = lat;
        }
        s->sum += lat;
        s->count++;
        int64_t us = lat / 1000;
        s->hist[us < 0 ? 0 : us < hist_us ? us : hist_us]++;
        next += step;
        while (next <= now) {   // 間に合わなかった回は飛ばす（cyclictest と同じ）
            next += step;
            s->overruns++;
        }
    }
    return NULL;
}

// 遅れが us マイクロ秒以上だった回数（分布から）
static unsigned long long at_least(const Stat *s, long us)
{
    unsigned long long n = 0;
    for (long k = us < hist_us ? us : hist_us; k <= hist_us; k++)
        n += s->hist[k];
    return n;
}

// 分布から、全体の q（0〜1）までに入る遅れ（マイクロ秒、その区間の上の端）
static long percentile(const Stat *s, double q)
{
    uint64_t want = (uint64_t)(q * (double)s->count + 0.999999), acc = 0;
    for (long us = 0; us < hist_us; us++) {
        acc += s->hist[us];
        if (acc >= want)
            return us + 1;
    }
    return -1;      // 範囲の外
}

// 百分位の表示: 「<N」か、範囲の外なら「>=H」
static const char *pct(const Stat *s, double q, char *buf, size_t size)
{
    long v = percentile(s, q);
    if (v < 0)
        snprintf(buf, size, ">=%ld", hist_us);
    else
        snprintf(buf, size, "<%ld", v);
    return buf;
}

static void usage(void)
{
    fprintf(stderr, "usage: latency [-i US] [-l N | -D SEC] [-t N] [-p PRIO] [-m] [-b] [-a CPU] [-H US] [-h] [-e US] [-q]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    int nthreads = 0, mlock_all = 0, show_hist = 0, c;
    while ((c = getopt(argc, argv, "i:l:D:t:p:mba:H:he:q")) != -1) {
        switch (c) {
        case 'i': interval_us = atol(optarg); break;
        case 'l': loops = strtoull(optarg, NULL, 10); break;
        case 'D': duration = atof(optarg); break;
        case 't': nthreads = atoi(optarg); break;
        case 'p': prio = atoi(optarg); break;
        case 'm': mlock_all = 1; break;
        case 'b': busy = 1; break;
        case 'a': cpu_base = atoi(optarg); break;
        case 'H': hist_us = atol(optarg); break;
        case 'h': show_hist = 1; break;
        case 'e': event_us = atol(optarg); break;
        case 'q': break;
        default: usage();
        }
    }
    if (interval_us <= 0 || hist_us <= 0 || nthreads < 0 || nthreads > 64)
        usage();
    if (mlock_all && mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        perror("latency: mlockall");
    int n = nthreads ? nthreads : 1;
    Stat *st = calloc((size_t)n, sizeof *st);
    for (int i = 0; i < n; i++) {
        st[i].id = i;
        st[i].hist = calloc((size_t)hist_us + 1, sizeof *st[i].hist);
        if (!st[i].hist) {
            fprintf(stderr, "latency: out of memory\n");
            return 1;
        }
    }
    printf("latency: interval %ld us, %s, %s, %s%s\n", interval_us,
           duration > 0 ? "duration" : "loops", busy ? "busy wait" : "clock_nanosleep (TIMER_ABSTIME)",
           nthreads ? "threads" : "main thread", prio > 0 ? ", SCHED_FIFO" : "");
    if (duration > 0)
        printf("  duration %.1f s\n", duration);
    else
        printf("  loops %llu\n", (unsigned long long)loops);
    if (nthreads) {
        pthread_attr_t attr;    // スタックは小さく（mlockall のとき Linux は全部を固定するので。cyclictest と同じ）
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        for (int i = 0; i < n; i++) {
            int e = pthread_create(&st[i].th, &attr, measure, &st[i]);
            if (e) {
                fprintf(stderr, "latency: pthread_create (thread %d): %s\n", i, strerror(e));
                return 1;
            }
        }
        for (int i = 0; i < n; i++)
            pthread_join(st[i].th, NULL);
    } else {
        if (prio > 0) {
            struct sched_param sp = {.sched_priority = prio};
            if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0)
                st[0].setprio_err = errno;
        }
        measure(&st[0]);
    }
    for (int i = 0; i < n; i++) {
        Stat *s = &st[i];
        if (s->setprio_err)
            fprintf(stderr, "latency: T%d: could not set SCHED_FIFO: %s\n", i, strerror(s->setprio_err));
        printf("T%d: count %llu  min %.2f  avg %.2f  max %.2f us (at %llu)  overruns %llu\n", i,
               (unsigned long long)s->count, s->min / 1000.0, (double)s->sum / (double)s->count / 1000.0,
               s->max / 1000.0, (unsigned long long)s->max_at, (unsigned long long)s->overruns);
        char b1[24], b2[24], b3[24], b4[24];
        printf("    p50 %s  p99 %s  p99.9 %s  p99.99 %s us;  >=10 us %llu, >=50 us %llu, >=100 us %llu, >=%ld us %llu\n",
               pct(s, 0.5, b1, sizeof b1), pct(s, 0.99, b2, sizeof b2), pct(s, 0.999, b3, sizeof b3),
               pct(s, 0.9999, b4, sizeof b4),
               at_least(s, 10), at_least(s, 50), at_least(s, 100), hist_us, at_least(s, hist_us));
        for (int j = 0; j < s->nev; j++)
            printf("    late %.2f us at %.3f s\n", s->ev[j].lat / 1000.0, s->ev[j].at / 1e9);
        if (show_hist)
            for (long us = 0; us <= hist_us; us++)
                if (s->hist[us])
                    printf("    hist %s%ld %llu\n", us == hist_us ? ">=" : "", us, (unsigned long long)s->hist[us]);
    }
    return 0;
}
