// os/fs/diskio.c・writeback.c・blockcache.c を Linux でそのまま動かし、読む・書く・空ける・書き出す・捨てる・確保の失敗を
// 乱数で混ぜて、読んだものがいつも最後に書いたものか確かめる（run.sh）
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "diskio.h"
#include "writeback.h"
#include "../power/crashsim/bgcard.h"

#define SECTORS 12000
static uint8_t card[SECTORS][512], want[SECTORS][512];
static bool known[SECTORS];             // 空けた所は、書くまで何が読めてもよい
static uint64_t now, card_reads;
FRESULT f_open(FIL *f, const TCHAR *p, BYTE m) { (void)f, (void)p, (void)m; return FR_OK; }     // 使わない
static uint32_t seed;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

bool sd_init(void) { return true; }
bool sd_read(uint32_t s, uint32_t n, void *b) { if (s + n > SECTORS) return false; bg_before_read(); memcpy(b, card[s], n * 512); card_reads += n; maybe_step(); return true; }
bool sd_write(uint32_t s, uint32_t n, const void *b) { if (s + n > SECTORS) return false; memcpy(card[s], b, n * 512); return true; }
uint64_t timer_now_us(void) { maybe_step(); return now; }
void *vfs_block_alloc(size_t n) { return rnd(20) ? malloc(n) : NULL; }

int main(int argc, char **argv)
{
    static uint8_t b[300 * 512];
    seed = argc > 1 ? atoi(argv[1]) : 1;
    worker_init(argc > 3 ? argv[3] : "0", argv[1]);
    long ops = argc > 2 ? atol(argv[2]) : 100000, reads = 0;
    for (int s = 0; s < SECTORS; s++) {
        for (int i = 0; i < 512; i++)
            card[s][i] = rnd(256);
        known[s] = true;
    }
    memcpy(want, card, sizeof card);
    disk_initialize(0);
    uint32_t next = 0;
    for (long op = 0; op < ops; op++) {
        uint32_t n = rnd(6) ? 1 + rnd(8) : 1 + rnd(200), s = rnd(4) ? rnd(600) : rnd(SECTORS - n), k = rnd(100);
        if (rnd(4) == 0 && next + n < SECTORS)
            s = next;                   // 順に読む（先読み）
        now += rnd(3000);
        if (k < 70) {
            diskio_no_cache(rnd(10) == 0);
            if (disk_read(0, b, s, n) != RES_OK)
                return printf("read error at %u + %u\n", s, n), 1;
            for (uint32_t i = 0; i < n; i++)
                if (known[s + i] && memcmp(b + i * 512, want[s + i], 512))
                    return printf("op %ld: wrong data at sector %u (read %u + %u)\n", op, s + i, s, n), 1;
            reads += n;
            next = s + n;
        } else if (k < 90) {
            for (uint32_t i = 0; i < n * 512; i++)
                b[i] = rnd(256);
            if (disk_write(0, b, s, n) != RES_OK)
                return printf("write error\n"), 1;
            memcpy(want[s], b, n * 512);
            memset(known + s, 1, n);
        } else if (k < 94) {
            LBA_t rt[2] = {s, s + n - 1};
            disk_ioctl(0, CTRL_TRIM, rt);
            memset(known + s, 0, n);
        } else if (k < 98) {
            diskio_writeback(rnd(2));
        } else if (k == 98 && rnd(30) == 0) {
            diskio_cache_drop();
        } else if (k == 99 && rnd(20) == 0) {      // 書き出してから、ほかの道でカードを書き換える（fsck.fat -a と同じ）
            diskio_writeback(true);
            for (uint32_t i = 0; i < n; i++)
                want[s + i][0] = card[s + i][0] ^= 1;
            if (!known[s])
                memset(known + s, 0, n);
            diskio_discard();
        }
    }
    diskio_writeback(true);
    for (int s = 0; s < SECTORS; s++)
        if (known[s] && memcmp(card[s], want[s], 512))
            return printf("wrong data on the card at %d\n", s), 1;
    uint64_t hit;
    size_t size = diskio_cache_size(&hit);
    printf("ok: seed %s, %ld sectors read, %llu from the card, %llu from the cache (%zu KB)\n", argc > 1 ? argv[1] : "1", reads,
           (unsigned long long)card_reads, (unsigned long long)hit, size >> 10);
    return 0;
}
