// Chapter 5: running on a fixed period (run period.c)
// Compare two ways of doing work every 1 ms (1000 times should take 1 s)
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

// pretend work (compute for about 0.2 ms)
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
    // 1. sleep 1 ms after each piece of work: falls behind by the time of the work
    long long start = now_ns();
    for (int i = 0; i < COUNT; i++) {
        work();
        struct timespec d = {0, PERIOD_NS};
        nanosleep(&d, NULL);
    }
    printf("sleep 1ms each time : %4lld ms for %d periods\n", (now_ns() - start) / 1000000, COUNT);

    // 2. decide the next wake-up time and sleep until it: delays do not build up
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    start = now_ns();
    long long worst = 0;
    for (int i = 0; i < COUNT; i++) {
        add_ns(&next, PERIOD_NS);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        long long late = now_ns() - (next.tv_sec * 1000000000LL + next.tv_nsec);   // delay from the scheduled time
        if (late > worst)
            worst = late;
        work();
    }
    printf("sleep until the time: %4lld ms for %d periods (late by %lld ns at most)\n", (now_ns() - start) / 1000000,
           COUNT, worst);
    return 0;
}
