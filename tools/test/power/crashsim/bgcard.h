// Linux で os/fs/writeback.c を動かす試験（sim.c・../../blockcache/bctest.c）の共通の部分: カードを待たない書き込みと、
// ファイルの操作の途中に割り込んで書き出しを進めるサービスのコアの代わり
#pragma once

#include <stdlib.h>
#include "writeback.h"

bool sd_write(uint32_t sector, uint32_t count, const void *buf);

static int worker;                      // N 回に 1 回ぐらい、diskio_step で少し進める（0 ならサービスのコアはいない）
static unsigned rs = 1, interleaved;
static unsigned bg_rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; return rs ^= rs << 5; }

// 時計を見る・カードを読む・操作の終わりのたびに呼ぶ
static void maybe_step(void)
{
    static int inside;
    if (!worker || inside || bg_rnd() % (unsigned)worker)
        return;
    inside = 1;
    if (diskio_pending())
        interleaved++;
    diskio_step();
    inside = 0;
}

static struct { int on; uint32_t sector, count; const void *buf; } bg;  // 途中の書き込み（カードに届くのは終わったとき）

static void bg_finish(void)
{
    sd_write(bg.sector, bg.count, bg.buf);
    bg.on = 2;
}

// sd_read の頭で。本物は途中の書き込みを必ず先に終わらせる。まだのときに読んでも、上に重ねて正しくなることも見る
static void bg_before_read(void)
{
    if (bg.on == 1 && bg_rnd() % 2)
        bg_finish();
}

bool sd_write_start(uint32_t sector, uint32_t count, const void *buf)
{
    if (bg.on)
        abort();
    bg.on = 1;
    bg.sector = sector;
    bg.count = count;
    bg.buf = buf;
    return true;
}

int sd_write_poll(void)
{
    if (bg.on == 1 && bg_rnd() % 3 == 0)
        bg_finish();
    if (bg.on != 2)
        return 0;
    bg.on = 0;
    return 1;
}

static void worker_init(const char *n, const char *seed)
{
    worker = n ? atoi(n) : 0;
    rs = seed ? (unsigned)atoi(seed) | 1 : 1;
    atomic_store(&diskio_worker, worker != 0);
}
