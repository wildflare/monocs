// FNV-1a（64 ビット）。コンパイルのキャッシュ（os/slimcc/cache.c）・.monocs-plan（os/slimcc/plan.c。bin/make/makefile.c と
// 同じ値）・カーネルの関数名の識別（os/kernel/ksym.c）
#pragma once

#include <stddef.h>
#include <stdint.h>

#define FNV_OFFSET  0xcbf29ce484222325ULL
#define FNV_PRIME   0x100000001b3ULL

// h（初めは FNV_OFFSET）に p の n バイトを混ぜる
static inline uint64_t fnv64(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < n; i++)
        h = (h ^ b[i]) * FNV_PRIME;
    return h;
}
