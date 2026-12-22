// sys/random.h: Linux と同じ getrandom（2026-12-04。libevent が読む）。中身は getentropy（BCM2835 の乱数の回路。
// os/board/rpi3/rng.c）。GRND_* は受け付けるだけ（いつも足りるまで待つ。待つのは短い）
#pragma once

#include <stddef.h>
#include <sys/types.h>

#define GRND_NONBLOCK 0x01
#define GRND_RANDOM   0x02
#define GRND_INSECURE 0x04

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags);
int getentropy(void *buf, size_t buflen);
