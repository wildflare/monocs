// 電源を急に切ったときに、ファイルがどう残るかを調べる（tools/test/power/run.sh）。Monocs で動かす。
//   pwrtest run [MS]   /root/pwr を作り直して書き続ける。MS が正なら、書き始めてからその時間でリセット（ウォッチドッグ。
//                      RAM の中のものは電源断と同じく消える。何をしている途中でも、SD カードへの書き出しの途中でも
//                      当たる。先にシェルの `watchdog off` で、カーネルが餌をやるのを止めておく）、
//                      負なら電源が切れるまで書き続ける、
//                      0・なしなら 2001 個で終わる。fsync が戻るたびに「synced N」
//   pwrtest check      残ったものを調べて 1 行で出す（「check: ok …」か「check: BAD …」）
// 書き方は 3 つを同時に:
//   log.bin   64 バイトの記録を足していく（16 個ごとに fsync）。fsync した分は残っていなければならない
//   state_a   書き直し: state.tmp に書いて rename（fsync なし）。古いか新しいかの、どちらかが丸ごと残るはず
//   state_b   同じく、rename の前に fsync する
//   d/fN      小さなファイルを作り、50 個前のものを消す。残ったものは中身が正しくなければならない
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DIR_ "/root/pwr"
#define REC 64

static uint32_t mix(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352d;
    x ^= x >> 15;
    x *= 0x846ca68b;
    return x ^ (x >> 16);
}

static uint32_t sum(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static void fill(uint8_t *p, size_t n, uint32_t seed)
{
    for (size_t i = 0; i < n; i++)
        p[i] = (uint8_t)mix(seed * 7919u + (uint32_t)i);
}

static void make_rec(uint8_t *r, uint32_t seq)
{
    memcpy(r, "PWR1", 4);
    memcpy(r + 4, &seq, 4);
    fill(r + 8, REC - 12, seq);
    uint32_t s = sum(r, REC - 4);
    memcpy(r + REC - 4, &s, 4);
}

// state のファイル: 「gen」4 バイト + 中身 + 合計
#define STATE_SIZE 6000
static void make_state(uint8_t *p, uint32_t gen)
{
    memcpy(p, &gen, 4);
    fill(p + 4, STATE_SIZE - 8, gen + 1000000);
    uint32_t s = sum(p, STATE_SIZE - 4);
    memcpy(p + STATE_SIZE - 4, &s, 4);
}

static size_t small_size(uint32_t k) { return 100 + mix(k) % 8000; }

static int write_file(const char *path, const void *p, size_t n, int do_fsync)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return -1;
    int ok = write(fd, p, n) == (ssize_t)n;
    if (do_fsync)
        ok = ok && fsync(fd) == 0;
    return close(fd) == 0 && ok ? 0 : -1;
}

// ms ミリ秒後にリセットするようにウォッチドッグを入れる（BCM2835。Linux の bcm2835_wdt.c と同じ番地・値。時間の
// 単位は 1/65536 秒、20 ビット）。試験だけのもの
static void arm_reset(long ms)
{
#if __has_include(<monocs.h>)
    volatile uint32_t *rstc = (volatile uint32_t *)0x3F10001C, *wdog = (volatile uint32_t *)0x3F100024;
    uint32_t ticks = (uint32_t)(ms * 65536 / 1000);
    *wdog = 0x5a000000 | (ticks & 0xFFFFF);
    *rstc = 0x5a000000 | (*rstc & ~0x30u) | 0x20;
#else
    (void)ms;
#endif
}

static void rm_tree(const char *path)
{
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        char p[512];
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            snprintf(p, sizeof p, "%s/%s", path, e->d_name);
            rm_tree(p);
        }
        closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

static int run(long reset_ms)
{
    rm_tree(DIR_);
    mkdir(DIR_, 0755);
    mkdir(DIR_ "/d", 0755);
    static uint8_t st[STATE_SIZE];
    make_state(st, 0);
    write_file(DIR_ "/state_a", st, STATE_SIZE, 1);
    write_file(DIR_ "/state_b", st, STATE_SIZE, 1);
    int log = open(DIR_ "/log.bin", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (log < 0) {
        perror("log.bin");
        return 1;
    }
    sync();
    printf("started\n");
    fflush(stdout);
    if (reset_ms > 0)
        arm_reset(reset_ms);
    uint8_t rec[REC];
    static uint8_t small[8200];
    for (uint32_t i = 0;; i++) {
        make_rec(rec, i);
        if (write(log, rec, REC) != REC) {
            perror("write");
            return 1;
        }
        if (i % 16 == 15) {
            fsync(log);
            printf("synced %u\n", i + 1);       // 記録 0〜i は残っていなければならない
            fflush(stdout);
        }
        if (i % 8 == 0) {
            uint32_t gen = i / 8 + 1;
            make_state(st, gen);
            write_file(DIR_ "/state.tmp", st, STATE_SIZE, 0);
            rename(DIR_ "/state.tmp", DIR_ "/state_a");
            write_file(DIR_ "/stateb.tmp", st, STATE_SIZE, 1);
            rename(DIR_ "/stateb.tmp", DIR_ "/state_b");
        }
        char p[512];
        snprintf(p, sizeof p, DIR_ "/d/f%u", i);
        size_t n = small_size(i);
        fill(small, n, i + 2000000);
        write_file(p, small, n, 0);
        if (i >= 50) {
            snprintf(p, sizeof p, DIR_ "/d/f%u", i - 50);
            unlink(p);
        }
        if (reset_ms == 0 && i >= 2000)
            break;
    }
    close(log);
    printf("finished\n");
    return 0;
}

static int check(void)
{
    int bad = 0;
    char msg[512] = "";
    size_t m = 0;
    // log.bin
    FILE *f = fopen(DIR_ "/log.bin", "rb");
    long valid = 0, tail = 0, zero_tail = 1;
    if (!f) {
        m += snprintf(msg + m, sizeof msg - m, " log.bin missing;");
        bad = 1;
    } else {
        uint8_t r[REC], want[REC];
        size_t n;
        while ((n = fread(r, 1, REC, f)) == REC) {
            make_rec(want, (uint32_t)valid);
            if (memcmp(r, want, REC) != 0)
                break;
            valid++;
        }
        // 正しい記録の後ろに残ったもの
        fseek(f, valid * REC, SEEK_SET);
        int c;
        while ((c = fgetc(f)) != EOF) {
            tail++;
            if (c)
                zero_tail = 0;
        }
        fclose(f);
        m += snprintf(msg + m, sizeof msg - m, " log %ld records", valid);
        if (tail)
            m += snprintf(msg + m, sizeof msg - m, " + %ld %s bytes", tail, zero_tail ? "zero" : "garbage");
        m += snprintf(msg + m, sizeof msg - m, ";");
    }
    // state_a・state_b
    const char *names[] = {"state_a", "state_b"};
    for (int k = 0; k < 2; k++) {
        static uint8_t st[STATE_SIZE], want[STATE_SIZE];
        char p[512];
        snprintf(p, sizeof p, DIR_ "/%s", names[k]);
        FILE *g = fopen(p, "rb");
        size_t n = g ? fread(st, 1, STATE_SIZE, g) : 0;
        int extra = g && fgetc(g) != EOF;
        if (g)
            fclose(g);
        uint32_t gen = 0;
        if (n == STATE_SIZE)
            memcpy(&gen, st, 4);
        make_state(want, gen);
        if (!g || n != STATE_SIZE || extra || memcmp(st, want, STATE_SIZE) != 0) {
            m += snprintf(msg + m, sizeof msg - m, " %s BROKEN (%s, %zu bytes);", names[k], g ? "bad content" : "missing", n);
            bad = 1;
        } else {
            m += snprintf(msg + m, sizeof msg - m, " %s gen %u;", names[k], gen);
        }
    }
    // d/
    DIR *d = opendir(DIR_ "/d");
    int nfiles = 0, nbad = 0, nempty = 0;
    if (d) {
        struct dirent *e;
        static uint8_t buf[9000], want[9000];
        while ((e = readdir(d))) {
            unsigned k;
            if (sscanf(e->d_name, "f%u", &k) != 1)
                continue;
            nfiles++;
            char p[800];
            snprintf(p, sizeof p, DIR_ "/d/%s", e->d_name);
            FILE *g = fopen(p, "rb");
            size_t n = g ? fread(buf, 1, sizeof buf, g) : 0;
            if (g)
                fclose(g);
            size_t wn = small_size(k);
            fill(want, wn, k + 2000000);
            if (n == 0)
                nempty++;   // 作ったところまで書き出され、中身はまだ（fsync していない新しいファイル。ないのと同じ）
            else if (n != wn || memcmp(buf, want, wn) != 0)
                nbad++;
        }
        closedir(d);
    }
    m += snprintf(msg + m, sizeof msg - m, " %d small files", nfiles);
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
    if (argc > 1 && !strcmp(argv[1], "run"))
        return run(argc > 2 ? atol(argv[2]) : 0);
    if (argc > 1 && !strcmp(argv[1], "check"))
        return check();
    fprintf(stderr, "usage: pwrtest run [MS] | check\n");
    return 2;
}
