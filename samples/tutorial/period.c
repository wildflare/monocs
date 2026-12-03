// 5 章: 決まった周期で動かす（run period.c）
// 1ms ごとに仕事をする（1000 回 = 1 秒のはず）を、2 つの書き方で比べる
#include <stdio.h>
#include <time.h>

#define PERIOD_NS 1000000L      // 1ms
#define COUNT 1000

static long long now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

// 仕事のつもり（0.2ms ほど計算する）
static volatile unsigned sink;
static void work(void)
{
    long long end = now_ns() + 200000;
    while (now_ns() < end)
        sink++;
}

static void add_ns(struct timespec *t, long ns)
{
    t->tv_nsec += ns;
    while (t->tv_nsec >= 1000000000L) {
        t->tv_nsec -= 1000000000L;
        t->tv_sec++;
    }
}

int main(void)
{
    // 1. 仕事のたびに 1ms 眠る: 仕事の時間の分だけ遅れていく
    long long start = now_ns();
    for (int i = 0; i < COUNT; i++) {
        work();
        struct timespec d = {0, PERIOD_NS};
        nanosleep(&d, NULL);
    }
    printf("sleep 1ms each time : %4lld ms for %d periods\n", (now_ns() - start) / 1000000, COUNT);

    // 2. 次に起きる時刻を決めて、その時刻まで眠る: 遅れがたまらない
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    start = now_ns();
    long long worst = 0;
    for (int i = 0; i < COUNT; i++) {
        add_ns(&next, PERIOD_NS);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        long long late = now_ns() - (next.tv_sec * 1000000000LL + next.tv_nsec);   // 決めた時刻からの遅れ
        if (late > worst)
            worst = late;
        work();
    }
    printf("sleep until the time: %4lld ms for %d periods (late by %lld ns at most)\n", (now_ns() - start) / 1000000,
           COUNT, worst);
    return 0;
}
