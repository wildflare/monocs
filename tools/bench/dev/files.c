// ファイルの速さ（tools/bench/run.py が使う）: files DIR
//   write    40MB を続けて書いて fsync（MB/s）
//   read     それを頭から読む（MB/s）。キャッシュ（32MB）より大きいので、続けて読めば SD カードから来る
//   small    4KB のファイルを 200 個作り、読み、消して、sync（1 秒あたりのファイルの数）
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

int main(int argc, char **argv)
{
    enum { MB = 40, SMALL = 200 };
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
    t = now();
    char name[32];
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < SMALL; i++) {
            snprintf(name, sizeof name, "bench.%d", i);
            if (k == 2) {
                if (unlink(name))
                    die("unlink");
                continue;
            }
            fd = open(name, k ? O_RDONLY : O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if ((k ? read(fd, buf, 4096) : write(fd, buf, 4096)) != 4096)
                die(name);
            close(fd);
        }
    sync();
    printf("small %.0f\n", SMALL / (now() - t));
    return 0;
}
