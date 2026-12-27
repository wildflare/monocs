// perf -s の試験のサービス: 呼ばれるたびに約 2ms 計算する（svc_burn）。眠る時間もあるように、10ms に 1 回
#include <monocs.h>
#include <stdint.h>
#include <time.h>

volatile unsigned sink;

static uint64_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + (uint64_t)t.tv_nsec / 1000;
}

__attribute__((noinline)) static void svc_burn(void)
{
    unsigned v = sink;
    for (int i = 0; i < 300000; i++)
        v = v * 1664525u + 1013904223u;
    sink = v;
}

int service_poll(void)
{
    static uint64_t next;
    if (now_us() < next)
        return 0;
    next = now_us() + 10000;
    svc_burn();
    return 1;
}
