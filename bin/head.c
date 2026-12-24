// head [-c [-]N | -n [-]N] [-qv] [FILE...]: ファイルの先頭の N 行（既定 10）・N バイト。N の前に - を付けると、終わりの
// N 行・N バイトを除いた全部。書き方と出力は GNU の head と同じ（2026-12-24 に作り直した。それまでは -n N だけ）
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "count.h"

// 終わりの n（行かバイト）を除いて出す: 全体を読んでから
static void all_but(FILE *f, long long n, bool bytes)
{
    size_t len;
    char *buf = count_read_all(f, &len);
    fwrite(buf, 1, bytes ? (n < (long long)len ? len - (size_t)n : 0) : count_last_lines(buf, len, n), stdout);
    free(buf);
}

static void head(FILE *f, struct count c)
{
    if (c.sign == '-') {
        all_but(f, c.n, c.bytes);
        return;
    }
    long long n = c.n;
    int ch;
    while (n > 0 && (ch = fgetc(f)) != EOF) {
        putchar(ch);
        if (c.bytes || ch == '\n')
            n--;
    }
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {
        {"bytes", required_argument, nullptr, 'c'}, {"lines", required_argument, nullptr, 'n'},
        {"quiet", no_argument, nullptr, 'q'}, {"silent", no_argument, nullptr, 'q'},
        {"verbose", no_argument, nullptr, 'v'}, {0},
    };
    struct count c = {.n = 10};
    int names = -1, o;      // 名前の行: -1 は 2 つ以上のときだけ
    count_old_style(argc, argv);
    while ((o = getopt_long(argc, argv, "c:n:qv", longs, nullptr)) != -1) {
        switch (o) {
        case 'c':
        case 'n':
            c.bytes = o == 'c';
            if (!count_parse(&c, optarg)) {
                fprintf(stderr, "head: invalid number of %s: '%s'\n", c.bytes ? "bytes" : "lines", optarg);
                return 1;
            }
            break;
        case 'q': names = 0; break;
        case 'v': names = 1; break;
        default:
            fprintf(stderr, "usage: head [-c [-]N | -n [-]N] [-qv] [FILE...]\n");
            return 1;
        }
    }
    if (names < 0)
        names = argc - optind > 1;
    int status = 0;
    bool first = true;
    for (int i = optind; i < argc || i == optind; i++) {
        const char *name = i < argc ? argv[i] : "-";
        FILE *f = count_open("head", name, &status);
        if (!f)
            continue;
        if (names)
            printf("%s==> %s <==\n", first ? "" : "\n", f == stdin ? "standard input" : name);
        first = false;
        head(f, c);
        if (f != stdin)
            fclose(f);
    }
    return status;
}
