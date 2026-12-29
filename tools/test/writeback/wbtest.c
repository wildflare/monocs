// SD カードへの書き出しをサービスのコアが進めている間に、3 本のスレッドで作る・上書き・rename・消す・読み直す（2026-12-29）
//   wbtest DIR run SEC [SEED]   DIR は空で始める。中身を確かめながら SEC 秒。終わりに、残るはずのものを DIR/list に書く。いちばん長く
//                               待った write・open も出す（標準エラー。速さの測定用。環境変数
//                               NOFSYNC=1 で fsync をしない）
//   wbtest DIR check            list のとおりに残っているか（再起動の後に）
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define NT 3
#define NF 40
#define MAXSZ 150000
static const char *dir;
static unsigned seed = 1;
static int sec;
static unsigned gen[NT][NF];        // 0 = ない
static atomic_int bad;
static double slow[NT];
static long ops[NT];

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static unsigned rnd(unsigned *s) { *s ^= *s << 13; *s ^= *s >> 17; return *s ^= *s << 5; }
static size_t size_of(unsigned g) { return g * 2654435761u % (g % 5 ? 9000 : MAXSZ) + 1; }
static void fill(unsigned char *p, size_t n, unsigned g) { unsigned x = g * 7 + 1; for (size_t i = 0; i < n; i++) p[i] = (unsigned char)(rnd(&x) >> 5); }
static void name(char *b, int t, int f, const char *end) { sprintf(b, "%s/t%d_%d%s", dir, t, f, end); }

static int verify(int t, int f, unsigned g, unsigned char *a, unsigned char *b)
{
    char p[100];
    name(p, t, f, "");
    int fd = open(p, O_RDONLY);
    if (!g)
        return fd < 0 ? 0 : (close(fd), 1);
    if (fd < 0)
        return 1;
    size_t n = size_of(g), got = 0;
    for (ssize_t r; got <= n && (r = read(fd, a + got, MAXSZ + 1 - got)) > 0;)
        got += (size_t)r;
    close(fd);
    fill(b, n, g);
    return got != n || memcmp(a, b, n);
}

static void *work(void *arg)
{
    int t = (int)(long)arg;
    unsigned s = seed * 31 + (unsigned)t + 1, g = (unsigned)t + 1;
    unsigned char *a = malloc(MAXSZ + 2), *b = malloc(MAXSZ + 2);
    char p[100], q[100];
    for (double end = now() + sec; now() < end; ops[t]++) {
        int f = (int)(rnd(&s) % NF), k = (int)(rnd(&s) % 10);
        if (k < 5) {                // 作る・上書き（半分は別の名前に書いて置き換える）
            g += NT;
            size_t n = size_of(g);
            fill(b, n, g);
            name(p, t, f, "");
            name(q, t, f, k < 3 ? ".tmp" : "");
            double t0 = now();
            int fd = open(q, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            int ok = fd >= 0 && write(fd, b, n) == (ssize_t)n;
            if (rnd(&s) % 40 == 0 && !getenv("NOFSYNC"))
                ok &= fsync(fd) == 0, t0 = now();
            ok &= close(fd) == 0;
            if (k < 3)
                ok &= rename(q, p) == 0;
            if (now() - t0 > slow[t])
                slow[t] = now() - t0;
            gen[t][f] = g;
            if (!ok)
                bad++, perror(p);
        } else if (k < 6) {
            name(p, t, f, "");
            if (unlink(p) != (gen[t][f] ? 0 : -1))
                bad++, perror(p);
            gen[t][f] = 0;
        } else if (verify(t, f, gen[t][f], a, b)) {
            bad++;
            fprintf(stderr, "wrong content: t%d_%d\n", t, f);
        }
    }
    free(a); free(b);
    return 0;
}

int main(int argc, char **argv)
{
    char p[100];
    dir = argv[1];
    sprintf(p, "%s/list", dir);
    unsigned char *a = malloc(MAXSZ + 2), *b = malloc(MAXSZ + 2);
    if (!strcmp(argv[2], "check")) {
        FILE *l = fopen(p, "r");
        int t, f, n = 0;
        unsigned g;
        while (l && fscanf(l, "%d %d %u", &t, &f, &g) == 3)
            n++, bad += verify(t, f, g, a, b);
        printf("check: %d files, %d bad\n", n, bad);
        return n != NT * NF || bad;
    }
    sec = atoi(argv[3]);
    if (argc > 4)
        seed = (unsigned)atoi(argv[4]);
    mkdir(dir, 0755);
    pthread_t th[NT];
    for (long t = 1; t < NT; t++)
        pthread_create(&th[t], 0, work, (void *)t);
    work(0);
    for (int t = 1; t < NT; t++)
        pthread_join(th[t], 0);
    for (int t = 0; t < NT; t++)
        for (int f = 0; f < NF; f++)
            bad += verify(t, f, gen[t][f], a, b);
    FILE *l = fopen(p, "w");
    for (int t = 0; t < NT; t++)
        for (int f = 0; f < NF; f++)
            fprintf(l, "%d %d %u\n", t, f, gen[t][f]);
    fclose(l);
    fprintf(stderr, "%ld operations, longest wait %.0f %.0f %.0f ms\n", ops[0] + ops[1] + ops[2], slow[0] * 1e3, slow[1] * 1e3, slow[2] * 1e3);
    printf("run: %d bad\n", bad);
    return bad != 0;
}
