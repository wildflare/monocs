// os/libc/fts.c（my_*）と glibc の fts を、同じフォルダの木で比べる
#include "../../os/api/include/fts.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#undef fts_open
FTS *my_open(char *const *, int, int (*)(const FTSENT **, const FTSENT **));
FTSENT *my_read(FTS *), *my_children(FTS *, int);
int my_set(FTS *, FTSENT *, int), my_close(FTS *);
static int by_name(const FTSENT **a, const FTSENT **b) { return strcmp((*a)->fts_name, (*b)->fts_name); }

static char *walk(int mine, char **argv, int opt, int mode)
{
    char *out;
    size_t n;
    FILE *f = open_memstream(&out, &n);
    FTS *s = (mine ? my_open : fts_open)(argv, opt, by_name);
    if (!s) {
        fprintf(f, "open: %s\n", strerror(errno));
        fclose(f);
        return out;
    }
    if (mode & 1)
        for (FTSENT *c = (mine ? my_children : fts_children)(s, 0); c; c = c->fts_link)
            fprintf(f, "root %s\n", c->fts_name);
    FTSENT *p;
    int k = 0;
    while (errno = 0, (p = (mine ? my_read : fts_read)(s)) != NULL) {
        int info = p->fts_info == FTS_NSOK ? FTS_F : p->fts_info;
        fprintf(f, "%d %d [%.*s] [%s] %d %d e%d n%ld", info, p->fts_level, p->fts_pathlen, p->fts_path, p->fts_name, p->fts_pathlen, p->fts_namelen,
                p->fts_errno, p->fts_number++);
        if (info == FTS_F && !(opt & FTS_NOSTAT))
            fprintf(f, " size %ld", (long)p->fts_statp->st_size);
        fputs("\n", f);
        if ((mode & 1) && p->fts_info == FTS_D)
            for (FTSENT *c = (mine ? my_children : fts_children)(s, 0); c; c = c->fts_link)
                fprintf(f, "  child %s %d\n", c->fts_name, c->fts_level);
        if ((mode & 2) && p->fts_info == FTS_D && !strcmp(p->fts_name, "sub"))
            (mine ? my_set : fts_set)(s, p, FTS_SKIP);
        if ((mode & 4) && ++k == 5)
            break;
    }
    fprintf(f, "end %d\n", errno);
    fprintf(f, "close %d\n", (mine ? my_close : fts_close)(s));
    fclose(f);
    return out;
}

int main(void)
{
    char *sets[][5] = {{"d"}, {"d/"}, {"."}, {"./d", "a.txt"}, {"nothere", "d/sub", "a.txt"}, {"noread"}, {"d//"}, {"/"  "dev/null"}};    // 空の並びは、glibc が落ちるので比べない
    int opts[] = {FTS_PHYSICAL, FTS_LOGICAL, FTS_PHYSICAL | FTS_SEEDOT, FTS_PHYSICAL | FTS_NOSTAT, FTS_PHYSICAL | FTS_XDEV, 0x1000 | FTS_PHYSICAL};
    int bad = 0, n = 0;
    for (size_t i = 0; i < sizeof sets / sizeof sets[0]; i++)
        for (size_t o = 0; o < sizeof opts / sizeof opts[0]; o++)
            for (int mode = 0; mode < 8; mode++) {
                char *a = walk(0, sets[i], opts[o] | FTS_NOCHDIR, mode), *b = walk(1, sets[i], opts[o] | FTS_NOCHDIR, mode);
                n++;
                if (strcmp(a, b) && bad++ < 3)
                    printf("DIFF set %zu opt %#x mode %d\n--- glibc\n%s--- mine\n%s", i, opts[o], mode, a, b);
                free(a);
                free(b);
            }
    printf("%s: fts = glibc (%d 通り、違い %d)\n", bad ? "DIFF" : "ok", n, bad);
    return bad != 0;
}
