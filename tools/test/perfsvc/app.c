// perf -s の試験のアプリ: 0.5 秒計算し（app_burn）、0.5 秒眠る。サービスは、その間も動いている
#include <time.h>
#include <unistd.h>

volatile unsigned sink;

__attribute__((noinline)) static void app_burn(void)
{
    unsigned v = sink;
    for (int i = 0; i < 100000; i++)
        v = v * 1664525u + 1013904223u;
    sink = v;
}

int main(void)
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do {
        app_burn();
        clock_gettime(CLOCK_MONOTONIC, &b);
    } while ((b.tv_sec - a.tv_sec) * 1000000000L + b.tv_nsec - a.tv_nsec < 500000000L);
    usleep(500000);
    return 0;
}
