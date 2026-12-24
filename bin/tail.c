// tail [-c [+]N | -n [+]N] [-fqv] [-s SEC] [FILE...]: ファイルの最後の N 行（既定 10）・N バイト。N の前に + を付けると、
// N 行目・N バイト目から終わりまで。-f は、その後に書き足されたものを出し続ける（Ctrl-C で終わる）。書き方と出力は
// GNU の tail と同じ（2026-12-24 に作り直した。それまでは -n N だけ）
#define _DEFAULT_SOURCE     // fseeko・nanosleep
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "count.h"

static void tail(FILE *f, struct count c)
{
    size_t len, start = 0;
    char *buf = count_read_all(f, &len);
    if (c.sign == '+') {
        long long skip = c.n > 0 ? c.n - 1 : 0;     // +1 も +0 も初めから
        if (c.bytes)
            start = skip < (long long)len ? (size_t)skip : len;
        else
            for (; skip > 0 && start < len; start++)
                skip -= buf[start] == '\n';
    } else if (c.bytes) {
        start = c.n < (long long)len ? len - (size_t)c.n : 0;
    } else {
        start = count_last_lines(buf, len, c.n);
    }
    fwrite(buf + start, 1, len - start, stdout);
    free(buf);
}

// 書き足されたものを出し続ける。短くなったら、作り直されたとみて初めから（GNU と同じ）
static int follow(int nfiles, char **files, int names, double interval)
{
    long long pos[nfiles];
    int last = nfiles - 1;
    for (int i = 0; i < nfiles; i++) {
        struct stat st;
        pos[i] = stat(files[i], &st) == 0 ? (long long)st.st_size : -1;     // -1: 開けなかった
    }
    struct timespec wait = {(time_t)interval, (long)((interval - (double)(time_t)interval) * 1e9)};
    for (;;) {
        fflush(stdout);
        if (ferror(stdout))
            return 1;
        nanosleep(&wait, nullptr);
        for (int i = 0; i < nfiles; i++) {
            struct stat st;
            if (pos[i] < 0 || stat(files[i], &st) != 0 || st.st_size == pos[i])
                continue;
            if (st.st_size < pos[i]) {
                fprintf(stderr, "tail: %s: file truncated\n", files[i]);
                pos[i] = 0;
            }
            FILE *f = fopen(files[i], "r");
            if (!f)
                continue;
            if (names && last != i)
                printf("\n==> %s <==\n", files[i]);
            last = i;
            fseeko(f, pos[i], SEEK_SET);
            for (int ch; (ch = fgetc(f)) != EOF; pos[i]++)
                putchar(ch);
            fclose(f);
        }
    }
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {
        {"bytes", required_argument, nullptr, 'c'}, {"lines", required_argument, nullptr, 'n'},
        {"follow", no_argument, nullptr, 'f'}, {"sleep-interval", required_argument, nullptr, 's'},
        {"quiet", no_argument, nullptr, 'q'}, {"silent", no_argument, nullptr, 'q'},
        {"verbose", no_argument, nullptr, 'v'}, {0},
    };
    struct count c = {.n = 10};
    int names = -1, o;      // 名前の行: -1 は 2 つ以上のときだけ
    bool keep = false;
    double interval = 1;
    count_old_style(argc, argv);
    while ((o = getopt_long(argc, argv, "c:n:fFs:qv", longs, nullptr)) != -1) {
        switch (o) {
        case 'c':
        case 'n':
            c.bytes = o == 'c';
            if (!count_parse(&c, optarg)) {
                fprintf(stderr, "tail: invalid number of %s: '%s'\n", c.bytes ? "bytes" : "lines", optarg);
                return 1;
            }
            break;
        case 'f':
        case 'F': keep = true; break;
        case 's': interval = atof(optarg); break;
        case 'q': names = 0; break;
        case 'v': names = 1; break;
        default:
            fprintf(stderr, "usage: tail [-c [+]N | -n [+]N] [-fqv] [-s SEC] [FILE...]\n");
            return 1;
        }
    }
    if (names < 0)
        names = argc - optind > 1;
    int status = 0;
    bool first = true;
    for (int i = optind; i < argc || i == optind; i++) {
        const char *name = i < argc ? argv[i] : "-";
        FILE *f = count_open("tail", name, &status);
        if (!f)
            continue;
        if (names)
            printf("%s==> %s <==\n", first ? "" : "\n", f == stdin ? "standard input" : name);
        first = false;
        tail(f, c);
        if (f != stdin)
            fclose(f);
    }
    if (keep && optind < argc)
        return follow(argc - optind, argv + optind, names, interval);
    return status;
}
