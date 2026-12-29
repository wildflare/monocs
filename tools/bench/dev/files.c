// ファイルの速さ（tools/bench/run.py が使う）: files DIR
//   write    40MB を続けて書いて fsync（MB/s）
//   read     それを頭から読む（MB/s）。キャッシュ（32MB）より大きいので、続けて読めば SD カードから来る
//   small    4KB のファイルを 200 個作り、読み、消して、sync（1 秒あたりのファイルの数）。5 回のうち、いちばん速い回
//   small_sync  そのうちの sync の時間（ms。5 回の中央値）。すぐ前に 40MB を書いて消しているので、カードの中の後片付けで
//            10〜170ms と揺れる（2026-12-29。前は 1 回だけ測っていて、small が 4 倍揺れた）
#ifdef __linux__
#define _GNU_SOURCE
#endif
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static char buf[65536];

static void die(const char *what)
{
    perror(what);
    exit(1);
}

static int by_value(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// 小さなファイルを 1 回。かかった時間を返し、終わりの sync の分を *flush に
static double small_files(int count, double *flush)
{
    double t = now();
    char name[32];
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < count; i++) {
            snprintf(name, sizeof name, "bench.%d", i);
            if (k == 2) {
                if (unlink(name))
                    die("unlink");
                continue;
            }
            int fd = open(name, k ? O_RDONLY : O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if ((k ? read(fd, buf, 4096) : write(fd, buf, 4096)) != 4096)
                die(name);
            close(fd);
        }
    double s = now();
    sync();
    *flush = now() - s;
    return now() - t;
}

int main(int argc, char **argv)
{
    enum { MB = 40, SMALL = 200, ROUNDS = 5 };
    if (argc < 2 || chdir(argv[1]))
        die("files DIR");
    for (size_t i = 0; i < sizeof buf; i++)
        buf[i] = (char)(i * 7 + (i >> 8));
    double t = now();
    int fd = open("bench.big", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    for (int i = 0; i < MB * 16; i++) {
        buf[0] = (char)i;
        if (write(fd, buf, sizeof buf) != sizeof buf)
            die("write");
    }
    if (fsync(fd))
        die("fsync");
#ifdef __linux__
    posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);   // Linux は空きメモリ全部をキャッシュに使うので、捨ててから読む（linux.py）
#endif
    close(fd);
    printf("write %.2f\n", MB / (now() - t));
    t = now();
    fd = open("bench.big", O_RDONLY);
    long total = 0;
    for (ssize_t n; (n = read(fd, buf, sizeof buf)) > 0;) {
        if (buf[0] != (char)(total / 65536))
            die("the contents are wrong");
        total += n;
    }
    close(fd);
    if (total != MB * 1048576L)
        die("read");
    printf("read %.2f\n", MB / (now() - t));
    unlink("bench.big");
    sync();
    double best = 0, flush[ROUNDS];
    for (int r = 0; r < ROUNDS; r++) {
        t = small_files(SMALL, &flush[r]);
        if (!r || t < best)
            best = t;
    }
    qsort(flush, ROUNDS, sizeof *flush, by_value);
    printf("small %.0f\nsmall_sync %.1f\n", SMALL / best, flush[ROUNDS / 2] * 1e3);
    return 0;
}
