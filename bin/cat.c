// cat [FILE...]: ファイルの中身を出す。なければ stdin（パイプ・<。キーボードなら Ctrl-D で終わり）。
// Monocs に付いてくるアプリ（/bin）
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        // ファイルがなければ stdin（パイプ・< のとき。キーボードなら Ctrl-D で終わり）
        int c;
        bool file = !isatty(0);
        while ((c = getchar()) != EOF && (file || c != 0x04)) {
            if (!file && c == '\r')
                c = '\n';
            putchar(c);
        }
        return 0;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i], O_RDONLY);
        ssize_t n = -1;
        static char buf[32768];
        while (fd >= 0 && (n = read(fd, buf, sizeof buf)) > 0)
            for (ssize_t done = 0, w; done < n; done += w)
                if ((w = write(1, buf + done, (size_t)(n - done))) < 0) {
                    fprintf(stderr, "cat: write error: %s\n", strerror(errno));
                    return 1;
                }
        if (n < 0) {
            fprintf(stderr, "cat: %s: %s\n", argv[i], strerror(errno));
            status = 1;
        }
        if (fd >= 0)
            close(fd);
    }
    return status;
}
