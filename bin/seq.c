// seq [-f FORMAT] [-s SEP] [-w] [FIRST [INCREMENT]] LAST: 数の並び（GNU と同じ。2026-11-27）。
// 整数だけなら整数で数える（大きな数でも誤差がない）。小数があれば、FIRST と INCREMENT の小数の桁の多いほうで出す
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool is_int(const char *s)
{
    if (*s == '+' || *s == '-')
        s++;
    if (!*s)
        return false;
    for (; *s; s++)
        if (*s < '0' || *s > '9')
            return false;
    return true;
}

static int decimals(const char *s)
{
    const char *d = strchr(s, '.');
    if (!d || strpbrk(s, "eE"))
        return 0;
    int n = 0;
    for (d++; *d >= '0' && *d <= '9'; d++)
        n++;
    return n;
}

static long double num(const char *s)
{
    char *end;
    errno = 0;
    long double v = strtold(s, &end);
    if (end == s || *end || isnan(v)) {
        fprintf(stderr, "seq: invalid floating point argument: '%s'\nTry 'seq --help' for more information.\n", s);
        exit(1);
    }
    return v;
}

int main(int argc, char **argv)
{
    const char *fmt = nullptr, *sep = "\n";
    bool width = false;
    int c;
    // 負の数（seq -5 3）をオプションと取り違えない: 数字・. で始まる語が来たらオプションの終わり
    while (optind < argc && argv[optind][0] == '-' && argv[optind][1] &&
           !strchr("0123456789.", argv[optind][1])) {
        c = getopt(argc, argv, "+f:s:w");
        if (c == -1)
            break;
        if (c == 'f')
            fmt = optarg;
        else if (c == 's')
            sep = optarg;
        else if (c == 'w')
            width = true;
        else
            return 1;
    }
    int n = argc - optind;
    if (n < 1 || n > 3) {
        fprintf(stderr, n < 1 ? "seq: missing operand\nTry 'seq --help' for more information.\n"
                              : "seq: extra operand '%s'\nTry 'seq --help' for more information.\n",
                n > 3 ? argv[optind + 3] : "");
        return 1;
    }
    const char *sf = n >= 2 ? argv[optind] : "1", *si = n == 3 ? argv[optind + 1] : "1", *sl = argv[argc - 1];
    long double first = num(sf), inc = num(si), last = num(sl);
    if (inc == 0) {
        fprintf(stderr, "seq: invalid Zero increment value: '%s'\nTry 'seq --help' for more information.\n", si);
        return 1;
    }
    bool ints = !fmt && is_int(sf) && is_int(si) && is_int(sl);
    // long long に入らない整数は long double（仮数 113 ビット）で数える（小数の桁 0）
    errno = 0;
    strtoll(sf, nullptr, 10), strtoll(si, nullptr, 10), strtoll(sl, nullptr, 10);
    if (ints && errno == ERANGE)
        ints = false;
    int prec = decimals(sf) > decimals(si) ? decimals(sf) : decimals(si);
    // -w: 最初と最後の幅の大きいほうに 0 で詰める
    int w = 0;
    if (width) {
        char a[64], b[64];
        snprintf(a, sizeof a, "%.*Lf", prec, first);
        snprintf(b, sizeof b, "%.*Lf", prec, last);
        w = (int)(strlen(a) > strlen(b) ? strlen(a) : strlen(b));
    }
    bool any = false;
    if (ints) {
        long long f = strtoll(sf, nullptr, 10), s = strtoll(si, nullptr, 10), l = strtoll(sl, nullptr, 10);
        for (long long v = f; s > 0 ? v <= l : v >= l; v += s) {
            if (any)
                fputs(sep, stdout);
            printf(width ? "%0*lld" : "%*lld", w, v);
            any = true;
            if ((s > 0 && v > l - s) || (s < 0 && v < l - s))
                break;  // あふれないように
        }
    } else {
        for (long long i = 0;; i++) {
            long double v = first + (long double)i * inc;
            if (inc > 0 ? v > last : v < last)
                break;
            if (any)
                fputs(sep, stdout);
            if (fmt)
                printf(fmt, (double)v);
            else
                printf(width ? "%0*.*Lf" : "%*.*Lf", w, prec, v);
            any = true;
        }
    }
    if (any)
        putchar('\n');
    return 0;
}
