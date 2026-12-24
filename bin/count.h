// head・tail が共有する部品: 数の書き方（-n 5・-n -5・-n +5・-c 1K・昔の -5）と、終わりから数える計算
#pragma once
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct count {
    long long n;
    char sign;      // 数の前に付いていた '+' か '-'（なければ 0）
    bool bytes;     // -c
};

// 数と、後ろの単位（GNU と同じ: b 512、K・M・G は 1024 の倍、KB・MB・GB は 1000 の倍、KiB も）
static bool count_parse(struct count *c, const char *s)
{
    c->sign = 0;
    if (*s == '+' || *s == '-')
        c->sign = *s++;
    if (!isdigit((unsigned char)*s))
        return false;
    char *end;
    errno = 0;
    c->n = strtoll(s, &end, 10);
    if (errno == ERANGE)
        return false;
    if (!*end)
        return true;
    if (!strcmp(end, "b")) {
        c->n *= 512;
        return true;
    }
    static const char units[] = "KMGT";
    const char *u = strchr(units, *end == 'k' ? 'K' : *end);
    if (!u || (end[1] && strcmp(end + 1, "B") && strcmp(end + 1, "iB")))
        return false;
    for (const char *p = units; p <= u; p++)
        c->n *= end[1] == 'B' ? 1000 : 1024;
    return true;
}

// 昔の書き方 -5 を -n5 に直す（最初の引数だけ）
static void count_old_style(int argc, char **argv)
{
    static char buf[32];
    if (argc > 1 && argv[1][0] == '-' && isdigit((unsigned char)argv[1][1]) && strlen(argv[1]) < sizeof buf - 2) {
        snprintf(buf, sizeof buf, "-n%s", argv[1] + 1);
        argv[1] = buf;
    }
}

static FILE *count_open(const char *cmd, const char *name, int *status)
{
    if (!strcmp(name, "-"))
        return stdin;
    FILE *f = fopen(name, "r");
    if (!f) {
        fprintf(stderr, "%s: cannot open '%s' for reading: %s\n", cmd, name, strerror(errno));
        *status = 1;
    }
    return f;
}

// 終わりまで読む（呼んだ側が free する）
static char *count_read_all(FILE *f, size_t *len)
{
    size_t cap = 64 * 1024, n = 0, k;
    char *buf = malloc(cap);
    while (buf && (k = fread(buf + n, 1, cap - n, f)) > 0) {
        n += k;
        if (n == cap)
            buf = realloc(buf, cap *= 2);
    }
    if (!buf) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    *len = n;
    return buf;
}

// 終わりの n 行が始まる位置
static size_t count_last_lines(const char *buf, size_t len, long long n)
{
    if (n <= 0)
        return len;
    size_t at = len;
    if (at > 0 && buf[at - 1] == '\n')
        at--;       // 最後の改行は数えない
    while (at > 0 && (buf[at - 1] != '\n' || --n > 0))
        at--;
    return at;
}
