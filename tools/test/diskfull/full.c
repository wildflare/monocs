// SD カードがいっぱいのとき、書けなかったことが伝わるか（run.sh）。空きを使い切ったカードの上で動かす
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static char block[65536];

static const char *why(void) { return errno == ENOSPC ? "ENOSPC" : errno ? strerror(errno) : "no error"; }

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "fill")) {     // 残りが N クラスタになるまで埋める
        int fd = open("/root/fill", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        while (write(fd, block, sizeof block) > 0) {}
        for (int i = 0; i < 1000 && write(fd, block, 512) > 0; i++) {}
        fprintf(stderr, "fill: %s\n", why());
        close(fd);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "unchecked")) {    // 確かめずに 0 で終わる
        printf("lost\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "exit")) {
        printf("lost\n");
        exit(0);
    }
    if (argc > 1 && !strcmp(argv[1], "status")) {       // 自分の値で終わる
        printf("lost\n");
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "checked")) {      // 標準出力の誤りを自分で見る
        errno = 0;
        int a = printf("lost\n"), b = fflush(stdout);
        fprintf(stderr, "printf %d fflush %d ferror %d %s\n", a, b, !!ferror(stdout), why());
        clearerr(stdout);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "raw")) {
        errno = 0;
        ssize_t n = write(1, "lost\n", 5);
        fprintf(stderr, "write %zd %s\n", n, why());
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "system")) {       // 子の書けなかった印は、親に残らない
        int r = system("echo child > /root/child.txt");
        fprintf(stderr, "child %d parent ferror %d\n", r >> 8, !!ferror(stdout));
        printf("parent ok\n");
        return 0;
    }
    struct statvfs v;
    statvfs("/", &v);
    printf("free %lu\n", (unsigned long)v.f_bavail);
    errno = 0;
    FILE *f = fopen("/root/a.txt", "w");
    if (!f) {
        printf("fopen %s\n", why());
    } else {
        size_t n = fwrite("data", 1, 4, f);
        int r = fclose(f);
        printf("fwrite %zu fclose %d %s\n", n, r, why());
    }
    int fd = open("/root/b.txt", O_WRONLY | O_CREAT, 0644);
    errno = 0;
    ssize_t n = write(fd, block, 100);
    printf("write %zd %s\n", n, why());
    close(fd);
    errno = 0;
    int r = mkdir("/root/newdir", 0755);
    printf("mkdir %d %s\n", r, why());
    errno = 0;
    for (r = 0; r < 400; r++) {     // フォルダを伸ばせなくなるまで
        char name[64];
        snprintf(name, sizeof name, "/root/many/a-rather-long-file-name-%d.txt", r);
        if ((fd = open(name, O_WRONLY | O_CREAT, 0644)) < 0)
            break;
        close(fd);
    }
    printf("create %s\n", r < 400 ? why() : "always worked");
}
