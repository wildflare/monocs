// cat [FILE...]: ファイルの中身を出す。FILE がないか「-」なら stdin（パイプ・<・キーボード。キーボードは Ctrl-D で終わり）。
// Monocs に付いてくるアプリ（/bin）
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// まとめて読んで書く（1 文字ずつの getchar・putchar では、毎秒 1.7MB しか出ない。2026-12-27）
static int copy(int fd, const char *name)
{
    static char buf[65536];
    ssize_t n = -1;
    while (fd >= 0 && (n = read(fd, buf, sizeof buf)) > 0)
        for (ssize_t done = 0, w; done < n; done += w)
            if ((w = write(1, buf + done, (size_t)(n - done))) < 0) {
                fprintf(stderr, "cat: write error: %s\n", strerror(errno));
                exit(1);
            }
    if (n == 0)
        return 0;
    fprintf(stderr, "cat: %s: %s\n", name, strerror(errno));
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return copy(0, "-");
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-")) {
            status |= copy(0, "-");
            continue;
        }
        int fd = open(argv[i], O_RDONLY);
        status |= copy(fd, argv[i]);
        if (fd >= 0)
            close(fd);
    }
    return status;
}
