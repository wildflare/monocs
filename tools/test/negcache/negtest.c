// VFS の「ないとわかっているパス」（os/fs/fcache.c）の試験: 作る・消す・名前を変える・フォルダを動かすを乱数で繰り返して、
// stat と fopen の答えと、読んだ中身が、いつも本当の状態と同じか（2026-12-27 から中身も: フォルダの名前を変えた後に、
// ファイルのキャッシュの古い中身が見えていた。Linux でも Monocs でも「all ok」）。引数は回数と種
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { DIRS = 6, FILES = 60 };
static bool dir_at[DIRS];
static int file_at[DIRS][FILES];         // 0 はない。中身の番号
static int serial;
static int bad;

static char *dn(char *b, int d) { sprintf(b, "negtest.d/d%d", d); return b; }
static char *fn(char *b, int d, int f) { sprintf(b, "negtest.d/d%d/f%d", d, f); return b; }

static void look(int d, int f)
{
    char p[64];
    struct stat st;
    bool want = dir_at[d] && file_at[d][f], got = stat(fn(p, d, f), &st) == 0;
    FILE *fp = fopen(p, "r");
    if (got != want || !!fp != want) {
        if (bad++ < 5)
            printf("NG %s: want %d, stat %d, fopen %d\n", p, want, got, !!fp);
    }
    int v = 0;
    if (fp) {
        if (want && (fscanf(fp, "%d", &v) != 1 || v != file_at[d][f]) && bad++ < 5)
            printf("NG %s: contents %d, want %d\n", p, v, file_at[d][f]);
        fclose(fp);
    }
}

#ifdef __MONOCS__
// FAT の日時は地方時なので、タイムゾーンを変えても、見える時刻は同じ（キャッシュにあるファイルでも）
static void check_mtime(void)
{
    struct stat st;
    int h[2];
    look(0, 0);
    FILE *fp = fopen("negtest.c", "r");         // キャッシュに載せる
    if (fp)
        fclose(fp);
    for (int i = 0; i < 2; i++) {
        setenv("TZ", i ? "EST5" : "JST-9", 1);
        tzset();
        if (stat("negtest.c", &st))
            bad++;
        h[i] = localtime(&st.st_mtime)->tm_hour;
    }
    if (h[0] != h[1]) {
        bad++;
        printf("NG mtime: %d h and %d h\n", h[0], h[1]);
    }
}
#endif

int main(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 3000;
    srand(argc > 2 ? atoi(argv[2]) : 1);
    char p[64], q[64];
    if (system("rm -rf negtest.d") || mkdir("negtest.d", 0777))
        return 1;
    for (int i = 0; i < n; i++) {
        int d = rand() % DIRS, e = rand() % DIRS, f = rand() % FILES, g = rand() % FILES;
        for (int k = 0; k < 8; k++)
            look(rand() % DIRS, rand() % FILES);
        switch (rand() % 6) {
        case 0: case 1:                         // 作る
            // フォルダは 4 つまで（空いた名前がいつもあり、名前の変更がずっと起きるように）
            if (!dir_at[d] && dir_at[0] + dir_at[1] + dir_at[2] + dir_at[3] + dir_at[4] + dir_at[5] >= 4)
                break;
            if (!dir_at[d]) {
                if (mkdir(dn(p, d), 0777))
                    bad++;
                dir_at[d] = true;
            }
            FILE *fp = fopen(fn(p, d, f), "w");
            if (!fp || fprintf(fp, "%d\n", ++serial) < 0 || fclose(fp))
                bad++;
            file_at[d][f] = serial;
            break;
        case 2: case 3:                         // 消す
            if (dir_at[d] && file_at[d][f] && unlink(fn(p, d, f)))
                bad++;
            file_at[d][f] = 0;
            break;
        case 4:                                 // ファイルの名前を変える
            if (dir_at[d] && dir_at[e] && file_at[d][f] && (d != e || f != g)) {
                if (rename(fn(p, d, f), fn(q, e, g)))
                    bad++;
                file_at[e][g] = file_at[d][f];
                file_at[d][f] = 0;
            }
            break;
        case 5:                                 // フォルダの名前を変える（下のものも一緒に動く）
            if (dir_at[d] && !dir_at[e] && rand() % 4 == 0) {
                if (rename(dn(p, d), dn(q, e)))
                    bad++;
                dir_at[d] = false;
                dir_at[e] = true;
                memcpy(file_at[e], file_at[d], sizeof file_at[e]);
                memset(file_at[d], 0, sizeof file_at[d]);
            }
            break;
        }
    }
    for (int d = 0; d < DIRS; d++)
        for (int f = 0; f < FILES; f++)
            look(d, f);
#ifdef __MONOCS__
    check_mtime();
#endif
    if (system("rm -rf negtest.d"))
        bad++;
    printf(bad ? "%d NG\n" : "all ok\n", bad);
    return bad != 0;
}
