// VFS の「ないとわかっているパス」（os/fs/fcache.c）の試験: 作る・消す・名前を変える・フォルダを動かすを乱数で繰り返して、
// stat と fopen の答えが、いつも本当の状態と同じか（Linux でも Monocs でも「all ok」）。引数は回数と種
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { DIRS = 6, FILES = 60 };
static bool dir_at[DIRS], file_at[DIRS][FILES];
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
    if (fp)
        fclose(fp);
}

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
            if (!dir_at[d]) {
                if (mkdir(dn(p, d), 0777))
                    bad++;
                dir_at[d] = true;
            }
            FILE *fp = fopen(fn(p, d, f), "w");
            if (!fp || fclose(fp))
                bad++;
            file_at[d][f] = true;
            break;
        case 2: case 3:                         // 消す
            if (dir_at[d] && file_at[d][f] && unlink(fn(p, d, f)))
                bad++;
            file_at[d][f] = false;
            break;
        case 4:                                 // ファイルの名前を変える
            if (dir_at[d] && dir_at[e] && file_at[d][f] && (d != e || f != g)) {
                if (rename(fn(p, d, f), fn(q, e, g)))
                    bad++;
                file_at[d][f] = false;
                file_at[e][g] = true;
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
    if (system("rm -rf negtest.d"))
        bad++;
    printf(bad ? "%d NG\n" : "all ok\n", bad);
    return bad != 0;
}
