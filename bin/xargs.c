// xargs [-0] [-d DELIM] [-n N] [-L N] [-I REPLACE] [-r] [-t] [-a FILE] [-E EOF] [-s N] [COMMAND [ARG...]]
// 入力の語を引数にしてコマンドを動かす（GNU と同じ。2026-11-27）。既定は空白で区切り、' " \ で引用できる。
// コマンドの既定は echo。Monocs にはプロセスがないので system() で 1 つずつ動かす（-P は受け取るだけ）。
// 終了の値も GNU と同じ（コマンドが 1〜125 で終われば 123、255 なら 124 で止まる、ないコマンドは 127）
#define _GNU_SOURCE
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static char **base;         // コマンドと最初の引数
static int nbase;
static char **items;
static int nitems, capitems;
static bool trace, no_empty, null_sep;
static int delim = -1;
static long max_args = -1, max_lines = -1;
static const char *replace, *eof_str;
static int status;
static bool ran;

static void add_item(const char *s, size_t n)
{
    if (nitems == capitems) {
        capitems = capitems ? capitems * 2 : 256;
        items = realloc(items, (size_t)capitems * sizeof(char *));
    }
    items[nitems++] = strndup(s, n);
}

static void quote(char **buf, size_t *len, size_t *cap, const char *s)
{
    size_t need = *len + strlen(s) * 4 + 4;
    if (need > *cap) {
        *cap = need * 2;
        *buf = realloc(*buf, *cap);
    }
    char *o = *buf + *len;
    *o++ = '\'';
    for (; *s; s++) {
        if (*s == '\'') {
            memcpy(o, "'\\''", 4);
            o += 4;
        } else {
            *o++ = *s;
        }
    }
    *o++ = '\'';
    *o++ = ' ';
    *o = '\0';
    *len = (size_t)(o - *buf);
}

static char *subst(const char *arg, const char *with)
{
    size_t rl = strlen(replace), wl = strlen(with), cap = strlen(arg) + 1;
    for (const char *p = arg; (p = strstr(p, replace)); p += rl)
        cap += wl;
    char *out = malloc(cap), *o = out;
    const char *p = arg, *q;
    while ((q = strstr(p, replace))) {
        memcpy(o, p, (size_t)(q - p));
        o += q - p;
        memcpy(o, with, wl);
        o += wl;
        p = q + rl;
    }
    strcpy(o, p);
    return out;
}

// コマンドを 1 回動かす。止めるべきなら false
static bool run(char **args, int nargs, const char *repl_with)
{
    char *cmd = nullptr;
    size_t len = 0, cap = 0;
    for (int i = 0; i < nbase; i++) {
        if (repl_with) {
            char *s = subst(base[i], repl_with);
            quote(&cmd, &len, &cap, s);
            free(s);
        } else {
            quote(&cmd, &len, &cap, base[i]);
        }
    }
    for (int i = 0; i < nargs; i++)
        quote(&cmd, &len, &cap, args[i]);
    if (trace) {
        for (int i = 0; i < nbase; i++)
            fprintf(stderr, "%s%s", i ? " " : "", base[i]);
        for (int i = 0; i < nargs; i++)
            fprintf(stderr, " %s", args[i]);
        fputc('\n', stderr);
    }
    fflush(stdout);
    int r = system(cmd);
    free(cmd);
    ran = true;
    int code = r == -1 ? 127 : WIFEXITED(r) ? WEXITSTATUS(r) : 128;
    if (code == 127 || code == 126) {
        status = code;
        return false;
    }
    if (code == 255) {
        fprintf(stderr, "xargs: %s: exited with status 255; aborting\n", base[0]);
        status = 124;
        return false;
    }
    if (code >= 128) {
        status = 125;
        return false;
    }
    if (code)
        status = 123;
    return true;
}

// 入力を語に分ける。lines: 語ごとに「何行目の終わりか」を記録する（-L）
static int *line_end;

static void read_items(FILE *in)
{
    int c;
    char *buf = nullptr;
    size_t len = 0, cap = 0;
    bool have = false;
    int q = 0;          // 引用符の中
    int nline = 0;
#define PUT(ch)                                                                 \
    do {                                                                        \
        if (len + 1 >= cap) {                                                   \
            cap = cap ? cap * 2 : 128;                                          \
            buf = realloc(buf, cap);                                            \
        }                                                                       \
        buf[len++] = (char)(ch);                                                \
        have = true;                                                            \
    } while (0)
#define END()                                                                   \
    do {                                                                        \
        if (have) {                                                             \
            buf[len] = '\0';                                                    \
            if (eof_str && !strcmp(buf, eof_str))                               \
                goto done;                                                      \
            add_item(buf, len);                                                 \
            line_end = realloc(line_end, (size_t)capitems * sizeof(int));       \
            line_end[nitems - 1] = -1;                                          \
        }                                                                       \
        len = 0;                                                                \
        have = false;                                                           \
    } while (0)
    if (null_sep || delim >= 0) {
        int sep = null_sep ? 0 : delim;
        while ((c = fgetc(in)) != EOF) {
            if (c == sep) {
                have = true;
                END();
                if (nitems)
                    line_end[nitems - 1] = ++nline;
            } else {
                PUT(c);
            }
        }
        END();
        goto done;
    }
    if (replace) {
        // -I: 1 行が 1 つ（前の空白は除く）
        while ((c = fgetc(in)) != EOF) {
            if (c == '\n') {
                END();
                continue;
            }
            if (!have && (c == ' ' || c == '\t'))
                continue;
            PUT(c);
        }
        END();
        goto done;
    }
    while ((c = fgetc(in)) != EOF) {
        if (q) {
            if (c == q) {
                q = 0;
                have = true;
            } else if (c == '\n') {
                fprintf(stderr, "xargs: unmatched %s quote; by default quotes are special to xargs unless you use the -0 option\n",
                        q == '\'' ? "single" : "double");
                exit(1);
            } else {
                PUT(c);
            }
            continue;
        }
        if (c == '\'' || c == '"') {
            q = c;
            have = true;
            continue;
        }
        if (c == '\\') {
            int d = fgetc(in);
            if (d != EOF)
                PUT(d);
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n') {
            bool trailing_blank = len > 0 && (c == ' ' || c == '\t');
            (void)trailing_blank;
            END();
            if (c == '\n' && nitems)
                line_end[nitems - 1] = ++nline;
            continue;
        }
        PUT(c);
    }
    if (q) {
        fprintf(stderr, "xargs: unmatched %s quote; by default quotes are special to xargs unless you use the -0 option\n",
                q == '\'' ? "single" : "double");
        exit(1);
    }
    END();
done:
    free(buf);
#undef PUT
#undef END
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"null", no_argument, nullptr, '0'},
                                          {"delimiter", required_argument, nullptr, 'd'},
                                          {"max-args", required_argument, nullptr, 'n'},
                                          {"max-lines", required_argument, nullptr, 'L'},
                                          {"replace", optional_argument, nullptr, 'i'},
                                          {"no-run-if-empty", no_argument, nullptr, 'r'},
                                          {"verbose", no_argument, nullptr, 't'},
                                          {"arg-file", required_argument, nullptr, 'a'},
                                          {"max-procs", required_argument, nullptr, 'P'},
                                          {"max-chars", required_argument, nullptr, 's'},
                                          {}};
    FILE *in = stdin;
    int c;
    while ((c = getopt_long(argc, argv, "+0d:n:L:I:i::rta:E:e::P:s:x", longs, nullptr)) != -1) {
        switch (c) {
        case '0': null_sep = true; break;
        case 'd':
            delim = (unsigned char)optarg[0];
            if (optarg[0] == '\\' && optarg[1] == 'n')
                delim = '\n';
            else if (optarg[0] == '\\' && optarg[1] == 't')
                delim = '\t';
            break;
        case 'n': max_args = atol(optarg); if (max_args < 1) { fprintf(stderr, "xargs: value %s for -n option should be >= 1\n", optarg); return 1; } break;
        case 'L': max_lines = atol(optarg); break;
        case 'I': replace = optarg; break;
        case 'i': replace = optarg ? optarg : "{}"; break;
        case 'r': no_empty = true; break;
        case 't': trace = true; break;
        case 'a':
            in = fopen(optarg, "r");
            if (!in) {
                fprintf(stderr, "xargs: Cannot open input file '%s': %s\n", optarg, strerror(errno));
                return 1;
            }
            break;
        case 'E': eof_str = optarg; break;
        case 'e': eof_str = optarg; break;
        case 'P': case 's': case 'x': break;
        default: fprintf(stderr, "Try 'xargs --help' for more information.\n"); return 1;
        }
    }
    static char *echo_cmd[] = {(char *)"echo"};
    if (optind < argc) {
        base = argv + optind;
        nbase = argc - optind;
    } else {
        base = echo_cmd;
        nbase = 1;
    }
    read_items(in);
    if (replace) {
        for (int i = 0; i < nitems; i++)
            if (!run(nullptr, 0, items[i]))
                return status;
        return status;
    }
    if (nitems == 0) {
        if (!no_empty)
            run(nullptr, 0, nullptr);
        return status;
    }
    int i = 0;
    while (i < nitems) {
        int n = nitems - i;
        if (max_args > 0 && n > max_args)
            n = (int)max_args;
        if (max_lines > 0) {
            // -L N: N 行分の語
            int lines = 0, k = i;
            while (k < nitems) {
                k++;
                if (line_end[k - 1] >= 0 && ++lines >= max_lines)
                    break;
            }
            if (k - i < n || max_args <= 0)
                n = k - i;
        }
        if (!run(items + i, n, nullptr))
            return status;
        i += n;
    }
    return status;
}
