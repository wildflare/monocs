// uniq [-c] [-d] [-D] [-u] [-i] [-f N] [-s N] [-w N] [-z] [INPUT [OUTPUT]]: 続いた同じ行をまとめる（GNU と同じ。2026-11-27）
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "closeout.h"

static bool count, dups, all_dups, uniques, icase;
static long skip_fields, skip_chars, check_chars = -1;
static char eol = '\n';

// 比べる部分（-f の欄と -s の文字を飛ばし、-w の文字まで）
static const char *key(const char *s, size_t len, size_t *klen)
{
    const char *p = s, *end = s + len;
    for (long f = 0; f < skip_fields && p < end; f++) {
        while (p < end && isblank((unsigned char)*p))
            p++;
        while (p < end && !isblank((unsigned char)*p))
            p++;
    }
    for (long c = 0; c < skip_chars && p < end; c++)
        p++;
    size_t n = (size_t)(end - p);
    if (check_chars >= 0 && (size_t)check_chars < n)
        n = (size_t)check_chars;
    *klen = n;
    return p;
}

static bool same(const char *a, size_t al, const char *b, size_t bl)
{
    size_t ka, kb;
    const char *x = key(a, al, &ka), *y = key(b, bl, &kb);
    if (ka != kb)
        return false;
    return icase ? !strncasecmp(x, y, ka) : !memcmp(x, y, ka);
}

static FILE *out;

static void emit(const char *line, size_t len, long n)
{
    if ((dups && n < 2) || (uniques && n > 1))
        return;
    if (count)
        fprintf(out, "%7ld ", n);
    fwrite(line, 1, len, out);
    fputc(eol, out);
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"count", no_argument, nullptr, 'c'},
                                          {"repeated", no_argument, nullptr, 'd'},
                                          {"unique", no_argument, nullptr, 'u'},
                                          {"ignore-case", no_argument, nullptr, 'i'},
                                          {"skip-fields", required_argument, nullptr, 'f'},
                                          {"skip-chars", required_argument, nullptr, 's'},
                                          {"check-chars", required_argument, nullptr, 'w'},
                                          {"zero-terminated", no_argument, nullptr, 'z'},
                                          {}};
    int c;
    while ((c = getopt_long(argc, argv, "cdDuif:s:w:z", longs, nullptr)) != -1) {
        switch (c) {
        case 'c': count = true; break;
        case 'd': dups = true; break;
        case 'D': all_dups = true; break;
        case 'u': uniques = true; break;
        case 'i': icase = true; break;
        case 'f': skip_fields = atol(optarg); break;
        case 's': skip_chars = atol(optarg); break;
        case 'w': check_chars = atol(optarg); break;
        case 'z': eol = '\0'; break;
        default: fprintf(stderr, "Try 'uniq --help' for more information.\n"); return 1;
        }
    }
    if (all_dups && count) {
        fprintf(stderr, "uniq: printing all duplicated lines and repeat counts is meaningless\nTry 'uniq --help' for more information.\n");
        return 1;
    }
    FILE *in = stdin;
    out = stdout;
    if (optind < argc && strcmp(argv[optind], "-")) {
        in = fopen(argv[optind], "r");
        if (!in) {
            fprintf(stderr, "uniq: %s: %s\n", argv[optind], strerror(errno));
            return 1;
        }
    }
    if (optind + 1 < argc) {
        out = fopen(argv[optind + 1], "w");
        if (!out) {
            fprintf(stderr, "uniq: %s: %s\n", argv[optind + 1], strerror(errno));
            return 1;
        }
    }
    char *prev = nullptr, *line = nullptr;
    size_t pcap = 0, lcap = 0, plen = 0;
    long n = 0;
    ssize_t r;
    while ((r = getdelim(&line, &lcap, eol, in)) >= 0) {
        size_t len = (size_t)r;
        if (len && line[len - 1] == eol)
            len--;
        if (n && same(prev, plen, line, len)) {
            n++;
            if (all_dups) {
                if (n == 2) {
                    fwrite(prev, 1, plen, out);
                    fputc(eol, out);
                }
                fwrite(line, 1, len, out);
                fputc(eol, out);
            }
            continue;
        }
        if (n && !all_dups)
            emit(prev, plen, n);
        if (len + 1 > pcap) {
            pcap = len + 1;
            prev = realloc(prev, pcap);
        }
        memcpy(prev, line, len);
        plen = len;
        n = 1;
    }
    if (n && !all_dups)
        emit(prev, plen, n);
    if (out != stdout && !close_out(out, "uniq", argv[optind + 1]))
        return 1;
    return 0;
}
