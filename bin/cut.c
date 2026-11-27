// cut -b LIST | -c LIST | -f LIST [-d DELIM] [-s] [--complement] [--output-delimiter=STR] [-z] [FILE...]
// 行の一部を切り出す（GNU と同じ。-c は -b と同じくバイトで数える。2026-11-27）
#define _GNU_SOURCE
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXR 256
static struct {
    long lo, hi;            // 1 から。hi が 0 なら終わりまで
} ranges[MAXR];
static int nranges;
static bool complement, only_delim;
static char delim = '\t', eol = '\n';
static const char *out_delim;
static char mode;           // 'b' か 'f'

static void bad_list(const char *msg)
{
    fprintf(stderr, "cut: %s\nTry 'cut --help' for more information.\n", msg);
    exit(1);
}

static void parse_list(const char *s)
{
    char *copy = strdup(s);
    for (char *tok = strtok(copy, ","); tok; tok = strtok(nullptr, ",")) {
        if (nranges == MAXR)
            bad_list("too many ranges");
        long lo, hi;
        char *dash = strchr(tok, '-'), *end;
        if (!dash) {
            lo = hi = strtol(tok, &end, 10);
            if (*end || end == tok)
                bad_list("invalid byte/character position");
        } else {
            lo = dash == tok ? 1 : strtol(tok, &end, 10);
            if (dash != tok && end != dash)
                bad_list("invalid byte/character position");
            hi = dash[1] ? strtol(dash + 1, &end, 10) : 0;
            if (dash[1] && *end)
                bad_list("invalid byte/character position");
            if (dash == tok && !dash[1])
                bad_list("invalid range with no endpoint: -");
            if (hi && hi < lo)
                bad_list("invalid decreasing range");
        }
        if (lo < 1)
            bad_list("fields and positions are numbered from 1");
        ranges[nranges].lo = lo;
        ranges[nranges].hi = hi;
        nranges++;
    }
    free(copy);
}

static bool selected(long i)
{
    bool in = false;
    for (int k = 0; k < nranges && !in; k++)
        in = i >= ranges[k].lo && (ranges[k].hi == 0 || i <= ranges[k].hi);
    return in != complement;
}

static void cut_line(const char *line, size_t len)
{
    if (mode == 'b') {
        bool prev = false, any = false;
        for (size_t i = 0; i < len; i++) {
            bool sel = selected((long)i + 1);
            if (sel) {
                if (out_delim && any && !prev)
                    fputs(out_delim, stdout);
                putchar(line[i]);
                any = true;
            }
            prev = sel;
        }
        putchar(eol);
        return;
    }
    if (!memchr(line, delim, len)) {
        if (!only_delim) {
            fwrite(line, 1, len, stdout);
            putchar(eol);
        }
        return;
    }
    long field = 1;
    bool any = false;
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || line[i] == delim) {
            if (selected(field)) {
                if (any) {
                    if (out_delim)
                        fputs(out_delim, stdout);
                    else
                        putchar(delim);
                }
                fwrite(line + start, 1, i - start, stdout);
                any = true;
            }
            field++;
            start = i + 1;
        }
    }
    putchar(eol);
}

static void cut_file(FILE *f)
{
    char *line = nullptr;
    size_t cap = 0;
    ssize_t n;
    while ((n = getdelim(&line, &cap, eol, f)) >= 0) {
        if (n > 0 && line[n - 1] == eol)
            n--;
        cut_line(line, (size_t)n);
    }
    free(line);
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"complement", no_argument, nullptr, 1},
                                          {"output-delimiter", required_argument, nullptr, 2},
                                          {"only-delimited", no_argument, nullptr, 's'},
                                          {"zero-terminated", no_argument, nullptr, 'z'},
                                          {"bytes", required_argument, nullptr, 'b'},
                                          {"characters", required_argument, nullptr, 'c'},
                                          {"fields", required_argument, nullptr, 'f'},
                                          {"delimiter", required_argument, nullptr, 'd'},
                                          {}};
    int c;
    while ((c = getopt_long(argc, argv, "b:c:f:d:snz", longs, nullptr)) != -1) {
        switch (c) {
        case 'b':
        case 'c':
        case 'f':
            if (mode)
                bad_list("only one type of list may be specified");
            mode = c == 'f' ? 'f' : 'b';
            parse_list(optarg);
            break;
        case 'd':
            if (strlen(optarg) > 1)
                bad_list("the delimiter must be a single character");
            delim = optarg[0];
            break;
        case 's': only_delim = true; break;
        case 'z': eol = '\0'; break;
        case 'n': break;
        case 1: complement = true; break;
        case 2: out_delim = optarg; break;
        default: fprintf(stderr, "Try 'cut --help' for more information.\n"); return 1;
        }
    }
    if (!mode)
        bad_list("you must specify a list of bytes, characters, or fields");
    int status = 0;
    if (optind >= argc)
        cut_file(stdin);
    for (int i = optind; i < argc; i++) {
        FILE *f = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
        if (!f) {
            fprintf(stderr, "cut: %s: %s\n", argv[i], strerror(errno));
            status = 1;
            continue;
        }
        cut_file(f);
        if (f != stdin)
            fclose(f);
    }
    return status;
}
