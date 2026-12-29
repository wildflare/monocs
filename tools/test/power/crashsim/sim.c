// 電源断の模擬（Linux）: FatFs と Monocs の os/fs/diskio.c（書き出しの順番）をそのまま動かし、SD カードへの
// 書き込みのコマンドをすべて記録する。crash.py が、コマンドの切れ目ごと（と複数セクタのコマンドの途中）で
// 電源が切れたイメージを作り、fsck.fat と下の check で調べる（tools/test/power/crashsim/test.sh）。
//   sim run BASE.img OUTDIR ITER   書き方は tools/test/power/pwrtest.c と同じ（log.bin・state_a・state_b・d/fN）。
//                                  VFS と同じく、1 つの操作の終わりに期限の来た書き出し（vfs_unlock）、fsync で
//                                  すべて書き出す。OUTDIR/cmds.bin（コマンド）と marks.txt（fsync が戻った時点）
//   sim check IMG MINSYNC          切れたイメージを FatFs で開き、pwrtest の check と同じことを調べる
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff.h"
#include "diskio.h"
#include "writeback.h"
#include "bgcard.h"

#define REC 64
#define STATE_SIZE 6000

// ---- SD カードと時計の代わり ----
static uint8_t *disk;
static size_t disk_size;
static FILE *cmds;
static uint64_t ncmds, fake_us;

bool sd_init(void) { return true; }

bool sd_read(uint32_t sector, uint32_t count, void *buf)
{
    if ((uint64_t)(sector + count) * 512 > disk_size)
        return false;
    bg_before_read();
    memcpy(buf, disk + (size_t)sector * 512, (size_t)count * 512);
    maybe_step();
    return true;
}

bool sd_write(uint32_t sector, uint32_t count, const void *buf)
{
    if ((uint64_t)(sector + count) * 512 > disk_size)
        return false;
    memcpy(disk + (size_t)sector * 512, buf, (size_t)count * 512);
    if (cmds) {
        fwrite(&sector, 4, 1, cmds);
        fwrite(&count, 4, 1, cmds);
        fwrite(buf, 512, count, cmds);
        ncmds++;
    }
    return true;
}

uint64_t timer_now_us(void) { maybe_step(); return fake_us; }
void *vfs_block_alloc(size_t size) { return malloc(size); }

DWORD get_fattime(void) { return ((DWORD)(2026 - 1980) << 25) | (12 << 21) | (4 << 16); }

// ---- pwrtest と同じ中身 ----
static uint32_t mix(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    return x ^ (x >> 16);
}

static void fill(uint8_t *p, size_t n, uint32_t seed)
{
    for (size_t i = 0; i < n; i++)
        p[i] = (uint8_t)mix(seed * 7919u + (uint32_t)i);
}

static void make_rec(uint8_t *r, uint32_t i) { fill(r, REC, i); memcpy(r, &i, 4); }
static void make_state(uint8_t *s, uint32_t gen) { fill(s, STATE_SIZE, gen + 1000000); memcpy(s, &gen, 4); }
static size_t small_size(uint32_t k) { return 100 + mix(k) % 8000; }

// VFS の 1 つの操作の終わり（vfs_unlock）と、時間が進むこと
static void op_end(void)
{
    fake_us += worker ? 30000 : 3000;   // 書き出しが、次の期限の後まで残ることもあるように
    diskio_writeback(false);
    maybe_step();
}

// 書いたばかりのものを読み直す（新しい表 → 書き出し中の表 → カードの順に見えること）
static void read_back(const char *path, const void *want, size_t n)
{
    static uint8_t got[9000];
    FIL f;
    UINT br = 0;
    diskio_cache_drop();
    if (f_open(&f, path, FA_READ) == FR_OK) {
        f_read(&f, got, sizeof got, &br);
        f_close(&f);
    }
    if (br != n || memcmp(got, want, n)) {
        fprintf(stderr, "read back %s: wrong content\n", path);
        exit(1);
    }
    op_end();
}

static void fsync_fil(FIL *f)
{
    f_sync(f);
    diskio_writeback(true);
}

static void write_file(const char *path, const void *p, size_t n, int do_fsync)
{
    FIL f;
    UINT bw;
    if (diskio_open_file(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        fprintf(stderr, "open %s failed\n", path);
        exit(1);
    }
    op_end();
    if (f_write(&f, p, (UINT)n, &bw) != FR_OK || bw != n) {
        fprintf(stderr, "%s: the card is full (FILL is too small)\n", path);
        exit(1);
    }
    op_end();
    if (do_fsync)
        fsync_fil(&f);
    f_close(&f);
    op_end();
}

// VFS の rename: 行き先があれば消してから（vfs.c の rename_unlocked）
static void rename_over(const char *from, const char *to)
{
    if (f_rename(from, to) == FR_EXIST) {
        f_unlink(to);
        f_rename(from, to);
    }
    op_end();
}

static int run(const char *base, const char *outdir, int iters)
{
    FILE *b = fopen(base, "rb");
    if (!b)
        return perror(base), 1;
    fseek(b, 0, SEEK_END);
    disk_size = (size_t)ftell(b);
    disk = malloc(disk_size);
    fseek(b, 0, SEEK_SET);
    if (fread(disk, 1, disk_size, b) != disk_size)
        return 1;
    fclose(b);
    static FATFS fs;
    if (f_mount(&fs, "", 1) != FR_OK)
        return fprintf(stderr, "mount failed\n"), 1;
    diskio_set_volume(&fs);
    // 始める前の形（pwrtest run の始めと同じ）を作ってから記録を始める
    f_mkdir("/pwr");
    f_mkdir("/pwr/d");
    static uint8_t st[STATE_SIZE];
    make_state(st, 0);
    write_file("/pwr/state_a", st, STATE_SIZE, 1);
    write_file("/pwr/state_b", st, STATE_SIZE, 1);
    if (getenv("FILL")) {       // 空きを FILL クラスタだけにする（空いた場所を何度も使い直すように）
        FIL big;
        DWORD keep = (DWORD)atoi(getenv("FILL"));
        f_open(&big, "/filler", FA_WRITE | FA_CREATE_ALWAYS);
        f_lseek(&big, (FSIZE_t)(fs.free_clst - keep) * fs.csize * 512);
        f_close(&big);
        diskio_writeback(true);
    }
    static FIL log;
    f_open(&log, "/pwr/log.bin", FA_WRITE | FA_OPEN_APPEND);
    f_sync(&log);
    diskio_writeback(true);
    char p[256];
    snprintf(p, sizeof p, "%s/start.img", outdir);
    FILE *o = fopen(p, "wb");
    fwrite(disk, 1, disk_size, o);
    fclose(o);
    snprintf(p, sizeof p, "%s/cmds.bin", outdir);
    cmds = fopen(p, "wb");
    snprintf(p, sizeof p, "%s/marks.txt", outdir);
    FILE *marks = fopen(p, "w");
    uint8_t rec[REC];
    static uint8_t small[8200];
    for (uint32_t i = 0; i < (uint32_t)iters; i++) {
        make_rec(rec, i);
        UINT bw;
        f_write(&log, rec, REC, &bw);
        op_end();
        if (i % 16 == 15) {
            fsync_fil(&log);
            fprintf(marks, "%llu %u\n", (unsigned long long)ncmds, i + 1);  // ここまでのコマンドで i+1 個が残る
        }
        if (i % 8 == 0) {
            uint32_t gen = i / 8 + 1;
            make_state(st, gen);
            write_file("/pwr/state.tmp", st, STATE_SIZE, 0);
            rename_over("/pwr/state.tmp", "/pwr/state_a");
            write_file("/pwr/stateb.tmp", st, STATE_SIZE, 1);
            rename_over("/pwr/stateb.tmp", "/pwr/state_b");
        }
        snprintf(p, sizeof p, "/pwr/d/f%u", i);
        size_t n = small_size(i);
        fill(small, n, i + 2000000);
        write_file(p, small, n, 0);
        if (i >= 50) {
            snprintf(p, sizeof p, "/pwr/d/f%u", i - 50);
            f_unlink(p);
            op_end();
        }
        // 同じ名前への上書き（5 つを順に。頭の 4 バイトが何回目か）
        snprintf(p, sizeof p, "/pwr/w%u", i % 5);
        n = small_size(i + 99);
        fill(small, n, i + 4000000);
        memcpy(small, &i, 4);
        write_file(p, small, n, 0);
        read_back(p, small, n);
        if (i >= 5) {               // 5 回前に書いたもの
            uint32_t k = i - 4;
            snprintf(p, sizeof p, "/pwr/w%u", k % 5);
            n = small_size(k + 99);
            fill(small, n, k + 4000000);
            memcpy(small, &k, 4);
            read_back(p, small, n);
        }
        // フォルダを作って中にファイルを置き、30 個前のものを消す（mkdir・rmdir の新しいクラスタ）
        if (i % 10 == 5) {
            snprintf(p, sizeof p, "/pwr/s%u", i);
            f_mkdir(p);
            op_end();
            snprintf(p, sizeof p, "/pwr/s%u/x", i);
            n = small_size(i + 77);
            fill(small, n, i + 3000000);
            write_file(p, small, n, 0);
            if (i >= 35) {
                snprintf(p, sizeof p, "/pwr/s%u/x", i - 30);
                f_unlink(p);
                op_end();
                snprintf(p, sizeof p, "/pwr/s%u", i - 30);
                f_unlink(p);
                op_end();
            }
        }
    }
    f_close(&log);
    diskio_writeback(true);
    fclose(cmds);
    fclose(marks);
    printf("%llu commands, %u steps between file operations\n", (unsigned long long)ncmds, interleaved);
    return 0;
}

static int check(const char *img, long minsync)
{
    FILE *b = fopen(img, "rb");
    if (!b)
        return perror(img), 2;
    fseek(b, 0, SEEK_END);
    disk_size = (size_t)ftell(b);
    disk = malloc(disk_size);
    fseek(b, 0, SEEK_SET);
    if (fread(disk, 1, disk_size, b) != disk_size)
        return 2;
    fclose(b);
    static FATFS fs;
    if (f_mount(&fs, "", 1) != FR_OK)
        return printf("check: BAD cannot mount\n"), 1;
    int bad = 0;
    char msg[512] = "";
    size_t m = 0;
    FIL f;
    UINT br;
    long valid = 0;
    if (f_open(&f, "/pwr/log.bin", FA_READ) == FR_OK) {
        uint8_t r[REC], want[REC];
        while (f_read(&f, r, REC, &br) == FR_OK && br == REC) {
            make_rec(want, (uint32_t)valid);
            if (memcmp(r, want, REC))
                break;
            valid++;
        }
        f_close(&f);
    }
    m += snprintf(msg + m, sizeof msg - m, " log %ld/%ld", valid, minsync);
    if (valid < minsync)
        bad = 1;
    const char *names[] = {"/pwr/state_a", "/pwr/state_b"};
    for (int k = 0; k < 2; k++) {
        static uint8_t st[STATE_SIZE + 1], want[STATE_SIZE];
        br = 0;
        FRESULT r = f_open(&f, names[k], FA_READ);
        if (r == FR_OK) {
            f_read(&f, st, sizeof st, &br);
            f_close(&f);
        }
        uint32_t gen = 0;
        if (br == STATE_SIZE)
            memcpy(&gen, st, 4);
        make_state(want, gen);
        if (r != FR_OK || br != STATE_SIZE || memcmp(st, want, STATE_SIZE)) {
            m += snprintf(msg + m, sizeof msg - m, " %s BROKEN(%s,%u)", names[k] + 5, r == FR_OK ? "content" : "missing", br);
            bad = 1;
        }
    }
    DIR d;
    FILINFO fi;
    int nbad = 0, n = 0, nempty = 0;
    if (f_opendir(&d, "/pwr/d") == FR_OK) {
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
            unsigned k;
            if (sscanf(fi.fname, "f%u", &k) != 1)
                continue;
            n++;
            char p[300];
            snprintf(p, sizeof p, "/pwr/d/%s", fi.fname);
            static uint8_t buf[9000], want[9000];
            br = 0;
            if (f_open(&f, p, FA_READ) == FR_OK) {
                f_read(&f, buf, sizeof buf, &br);
                f_close(&f);
            }
            size_t wn = small_size(k);
            fill(want, wn, k + 2000000);
            if (fi.fsize == 0 && br == 0) {
                nempty++;       // 作ったところまで書き出され、中身はまだ（fsync していない新しいファイル）
            } else if (br != wn || memcmp(buf, want, wn)) {
                if (!nbad)
                    m += snprintf(msg + m, sizeof msg - m, " [%s: %u of %zu bytes, size %lu]", fi.fname, br, wn,
                                  (unsigned long)fi.fsize);
                nbad++;
            }
        }
        f_closedir(&d);
    }
    // フォルダ sN の中の x
    int ndirs = 0, dbad = 0;
    if (f_opendir(&d, "/pwr") == FR_OK) {
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
            unsigned k;
            if (fi.fname[0] != 's' || sscanf(fi.fname, "s%u", &k) != 1)
                continue;
            ndirs++;
            char p[300];
            snprintf(p, sizeof p, "/pwr/%s/x", fi.fname);
            static uint8_t buf[9000], want[9000];
            br = 0;
            FILINFO xi;
            if (f_stat(p, &xi) != FR_OK || xi.fsize == 0)
                continue;
            if (f_open(&f, p, FA_READ) == FR_OK) {
                f_read(&f, buf, sizeof buf, &br);
                f_close(&f);
            }
            size_t wn = small_size(k + 77);
            fill(want, wn, k + 3000000);
            if (br != wn || memcmp(buf, want, wn))
                dbad++;
        }
        f_closedir(&d);
    }
    if (dbad) {
        m += snprintf(msg + m, sizeof msg - m, " dirs %d (%d BROKEN)", ndirs, dbad);
        bad = 1;
    }
    // 上書きした w0〜w4: 空か、どれかの回の中身がそのまま
    int wbad = 0;
    for (unsigned k = 0; k < 5; k++) {
        static uint8_t buf[9000], want[9000];
        char p[32];
        snprintf(p, sizeof p, "/pwr/w%u", k);
        br = 0;
        if (f_open(&f, p, FA_READ) != FR_OK)
            continue;
        unsigned long size = (unsigned long)f_size(&f);
        FRESULT r = f_read(&f, buf, sizeof buf, &br);
        f_close(&f);
        if (size == 0)
            continue;
        uint32_t i = 0;
        memcpy(&i, buf, 4);
        size_t wn = small_size(i + 99);
        fill(want, wn, i + 4000000);
        memcpy(want, &i, 4);
        if (r != FR_OK || i % 5 != k || br != wn || memcmp(buf, want, wn))
            wbad++;
    }
    if (wbad) {
        m += snprintf(msg + m, sizeof msg - m, " overwritten (%d BROKEN)", wbad);
        bad = 1;
    }
    m += snprintf(msg + m, sizeof msg - m, " small %d", n);
    if (nempty)
        m += snprintf(msg + m, sizeof msg - m, " (%d empty)", nempty);
    if (nbad) {
        m += snprintf(msg + m, sizeof msg - m, " (%d BROKEN)", nbad);
        bad = 1;
    }
    printf("check: %s%s\n", bad ? "BAD" : "ok", msg);
    return bad;
}

int main(int argc, char **argv)
{
    worker_init(getenv("WORKER"), getenv("SEED"));
    if (argc == 5 && !strcmp(argv[1], "run"))
        return run(argv[2], argv[3], atoi(argv[4]));
    if (argc == 4 && !strcmp(argv[1], "check"))
        return check(argv[2], atol(argv[3]));
    fprintf(stderr, "usage: sim run BASE.img OUTDIR ITER | sim check IMG MINSYNC\n");
    return 2;
}
