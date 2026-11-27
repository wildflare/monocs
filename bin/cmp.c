// cmp [-b] [-l] [-s] [-i SKIP] [-n LIMIT] FILE1 [FILE2]: 2 つのファイルをバイトで比べる（GNU と同じ。2026-11-27）。
// 同じなら 0、違えば 1（最初の違いの位置を出す）、誤りは 2。FILE2 がない・- は標準入力
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static FILE *open_in(const char *name)
{
    if (!strcmp(name, "-"))
        return stdin;
    FILE *f = fopen(name, "rb");
    if (!f) {
        fprintf(stderr, "cmp: %s: %s\n", name, strerror(errno));
        exit(2);
    }
    return f;
}

static void show_byte(int c)
{
    // GNU の -b: 文字を ^ や M- の形で
    if (c >= 128) {
        printf("M-");
        c -= 128;
    }
    if (c < 32)
        printf("^%c", c + 64);
    else if (c == 127)
        printf("^?");
    else
        putchar(c);
}

int main(int argc, char **argv)
{
    bool print_bytes = false, list = false, silent = false;
    long long skip = 0, limit = -1;
    int c;
    while ((c = getopt(argc, argv, "blsi:n:")) != -1) {
        switch (c) {
        case 'b': print_bytes = true; break;
        case 'l': list = true; break;
        case 's': silent = true; break;
        case 'i': skip = atoll(optarg); break;
        case 'n': limit = atoll(optarg); break;
        default: return 2;
        }
    }
    if (optind >= argc || argc - optind > 2) {
        fprintf(stderr, argc - optind > 2 ? "cmp: invalid --ignore-initial value '%s'\n" : "cmp: missing operand after 'cmp'\n",
                argc - optind > 2 ? argv[optind + 2] : "");
        return 2;
    }
    const char *n1 = argv[optind], *n2 = optind + 1 < argc ? argv[optind + 1] : "-";
    FILE *a = open_in(n1), *b = open_in(n2);
    for (long long k = 0; k < skip; k++) {
        if (fgetc(a) == EOF)
            break;
    }
    for (long long k = 0; k < skip; k++) {
        if (fgetc(b) == EOF)
            break;
    }
    long long pos = 1, line = 1;
    int status = 0, last = 0;
    // -l の位置の幅: 大きいほうのファイルの大きさ（-n があればそれ）の桁数（GNU と同じ）
    int width = 1;
    {
        struct stat sa, sb;
        long long big = 0;
        if (fstat(fileno(a), &sa) == 0 && S_ISREG(sa.st_mode))
            big = sa.st_size;
        if (fstat(fileno(b), &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size > big)
            big = sb.st_size;
        if (limit >= 0 && (limit < big || big == 0))
            big = limit;
        for (long long v = big; v >= 10; v /= 10)
            width++;
    }
    for (; limit < 0 || pos <= limit; pos++) {
        int x = fgetc(a), y = fgetc(b);
        if (x == EOF || y == EOF) {
            if (x != y) {
                if (!silent) {
                    // GNU 9: 短いほうの名前と、そこまでのバイト数・行
                    long long bytes = pos - 1;
                    if (bytes == 0)
                        fprintf(stderr, "cmp: EOF on %s which is empty\n", x == EOF ? n1 : n2);
                    else
                        fprintf(stderr, "cmp: EOF on %s after byte %lld, line %lld\n", x == EOF ? n1 : n2, bytes,
                                last == '\n' ? line - 1 : line);
                }
                status = 1;
            }
            break;
        }
        if (x != y) {
            status = 1;
            if (silent)
                break;
            if (list) {
                printf("%*lld %3o %3o\n", width, pos, x, y);
                continue;
            }
            printf("%s %s differ: byte %lld, line %lld", n1, n2, pos, line);
            if (print_bytes) {
                printf(" is %3o ", x);
                show_byte(x);
                printf(" %3o ", y);
                show_byte(y);
            }
            putchar('\n');
            break;
        }
        if (x == '\n')
            line++;
        last = x;
    }
    return status;
}
