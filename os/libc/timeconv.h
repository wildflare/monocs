// 細かい時計（timer_count。実機 19.2MHz = 52ns 刻み）・ナノ秒・struct timespec の変換

#pragma once
#include <stdint.h>
#include <time.h>
#include "timer.h"

#define NS_PER_SEC 1000000000ull

static inline uint64_t ns_of_count(uint64_t c)
{
    uint64_t f = timer_freq();
    return c / f * NS_PER_SEC + c % f * NS_PER_SEC / f;
}

static inline uint64_t count_of_ns(uint64_t ns)     // 切り上げ（早く起きないように）
{
    uint64_t f = timer_freq();
    return ns / NS_PER_SEC * f + (ns % NS_PER_SEC * f + NS_PER_SEC - 1) / NS_PER_SEC;
}

static inline bool timespec_ok(const struct timespec *t)
{
    return t->tv_nsec >= 0 && t->tv_nsec < (long)NS_PER_SEC;
}

static inline uint64_t timespec_ns(const struct timespec *t)
{
    return (uint64_t)t->tv_sec * NS_PER_SEC + (uint64_t)t->tv_nsec;
}

static inline struct timespec ns_timespec(uint64_t ns)
{
    return (struct timespec){(time_t)(ns / NS_PER_SEC), (long)(ns % NS_PER_SEC)};
}
