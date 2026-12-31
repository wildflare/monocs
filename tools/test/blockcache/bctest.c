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
static int past_end;                    // カードの終わりを越えて読もうとした数（実機では 1 回 2 秒止まる）
bool sd_read(uint32_t s, uint32_t n, void *b) { if (s + n > SECTORS) return past_end++, false; bg_before_read(); memcpy(b, card[s], n * 512); card_reads += n; maybe_step(); return true; }
bool sd_write(uint32_t s, uint32_t n, const void *b) { if (s + n > SECTORS) return false; memcpy(card[s], b, n * 512); return true; }
uint64_t timer_now_us(void) { maybe_step(); return now; }
void *vfs_block_alloc(size_t n) { return rnd(20) ? malloc(n) : NULL; }

static FATFS vol;                       // 窓（vol.win）を通る 1 セクタは、FAT・フォルダとして扱われる

// 2 つのフォルダを行き来しても、カードから読み直さないか。1 クラスタ 64 セクタ、間隔はいろいろ
static bool folders(void)
{
    static const int step[] = {64, 1024, 4096, 5440};
    for (int k = 0; k < 4; k++) {
        diskio_discard();
        uint64_t before = 0;
        for (int round = 0; round < 50; round++) {
            for (int d = 0; d < 2; d++)
                for (int i = 0; i < 40; i++)
                    if (disk_read(0, vol.win, 64 + d * step[k] + i, 1) != RES_OK || memcmp(vol.win, want[64 + d * step[k] + i], 512))
                        return false;
            if (round == 0)
                before = card_reads;
        }
        if (card_reads != before)
            return printf("folders %d sectors apart: %llu sectors read again\n", step[k], (unsigned long long)(card_reads - before)), false;
    }
    // 書いたばかりの窓のセクタは、書き出した後もカードから読まない
    memcpy(vol.win, want[300], 512);
    vol.win[0] ^= 1, want[300][0] ^= 1;
    uint64_t before = card_reads;
    if (disk_write(0, vol.win, 300, 1) != RES_OK)
        return false;
    before = card_reads;        // 書く前の中身を覚える分（remember_pre）は除く
    diskio_writeback(true);
    if (disk_read(0, vol.win, 300, 1) != RES_OK || memcmp(vol.win, want[300], 512))
        return false;
    return card_reads == before || (printf("a written folder sector was read again\n"), false);
}

// 最後のクラスタまで順に読んでも、先読みがカードの終わりを越えないか
static bool tail(void)
{
    static uint8_t b[3 * 512];
    vol.csize = 64, vol.n_fatent = 2 + 100, vol.database = SECTORS - 100 * 64;
    diskio_discard();
    past_end = 0;
    bool ok = true;
    for (uint32_t s = SECTORS - 300; s < SECTORS; s += 3)
        ok = ok && disk_read(0, b, s, 3) == RES_OK && !memcmp(b, card[s], sizeof b);
    vol.csize = 0, vol.n_fatent = 0, vol.database = 0;
    if (!ok || past_end)
        printf("NG: tail: %d reads past the end of the card\n", past_end);
    return ok && !past_end;
}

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
    vol = (FATFS){.fatbase = 32, .fsize = 100, .n_fats = 2, .database = 232, .csize = 8, .n_fatent = (SECTORS - 232) / 8 + 2};
    diskio_set_volume(&vol);
    if (!folders() || !tail())
        return 1;
    uint32_t next = 0;
    for (long op = 0; op < ops; op++) {
        uint32_t n = rnd(6) ? 1 + rnd(8) : 1 + rnd(200), s = rnd(4) ? rnd(600) : rnd(SECTORS - n), k = rnd(100);
        if (rnd(4) == 0 && next + n < SECTORS)
            s = next;                   // 順に読む（先読み）
        now += rnd(3000);
        if (k < 70) {
            diskio_no_cache(rnd(10) == 0);
            bool win = rnd(3) == 0;     // 窓を通す（1 セクタ）
            if (win)
                n = 1;
            if (disk_read(0, win ? vol.win : b, s, n) != RES_OK)
                return printf("read error at %u + %u\n", s, n), 1;
            if (win)
                memcpy(b, vol.win, 512);
            for (uint32_t i = 0; i < n; i++)
                if (known[s + i] && memcmp(b + i * 512, want[s + i], 512))
                    return printf("op %ld: wrong data at sector %u (read %u + %u)\n", op, s + i, s, n), 1;
            reads += n;
            next = s + n;
        } else if (k < 90) {
            bool win = rnd(3) == 0;
            if (win)
                n = 1;
            for (uint32_t i = 0; i < n * 512; i++)
                b[i] = rnd(256);
            if (win)
                memcpy(vol.win, b, 512);
            if (disk_write(0, win ? vol.win : b, s, n) != RES_OK)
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
