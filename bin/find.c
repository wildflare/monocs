// find [PATH...] [EXPRESSION]: ファイルを探す（GNU の find と同じ書き方。2026-11-27）。
// 条件: -name -iname -path -ipath -regex（拡張の正規表現）-type -size -empty -newer -mtime -mmin -true -false
// 動作: -print -print0 -printf -exec CMD {} ; / + -delete -prune -quit。オプション: -maxdepth -mindepth -depth
// 式: ! -not -a -and -o -or ( )（並べただけは -a）。動作がなければ -print を足す。並びは readdir の順（GNU と同じ）。
// -exec は system() で動かす（引数はシェルの引用符で囲む）。FAT にはシンボリックリンクがないので -L・-H は同じ
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    N_AND, N_OR, N_NOT, N_TRUE, N_FALSE, N_NAME, N_INAME, N_PATH, N_IPATH, N_REGEX, N_TYPE, N_SIZE, N_EMPTY,
    N_NEWER, N_MTIME, N_MMIN, N_PRINT, N_PRINT0, N_PRINTF, N_EXEC, N_EXECPLUS, N_DELETE, N_PRUNE, N_QUIT,
};

typedef struct Node {
    int kind;
    struct Node *l, *r;
    const char *s;          // パターン・書式
    char type;              // -type
    int cmp;                // -size・-mtime: -1 = より小さい、0 = ちょうど、1 = より大きい
    long long n;            // 数
    long long unit;         // -size の単位（バイト）
    time_t t;               // -newer
    regex_t re;
    char **argv;            // -exec の語（{} の位置は NULL ではなく "{}"）
    int argc;
    char **acc;             // -exec + でためた名前
    int nacc, capacc;
} Node;

static char **tok;
static int ntok, pos;
static int status;
static bool depth_first, quit_now;
static long max_depth = -1, min_depth = 0;
static time_t now;
static bool has_action;
static Node *execs[64];
static int nexecs;

static void die(const char *fmt, const char *arg)
{
    fprintf(stderr, "find: ");
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    exit(1);
}

static Node *node(int kind)
{
    Node *n = calloc(1, sizeof(Node));
    n->kind = kind;
    return n;
}

static const char *need_arg(const char *opt)
{
    if (pos >= ntok)
        die("missing argument to `%s'", opt);
    return tok[pos++];
}

// [+-]N
static void parse_num(Node *n, const char *s, const char *opt)
{
    n->cmp = *s == '+' ? 1 : *s == '-' ? -1 : 0;
    if (*s == '+' || *s == '-')
        s++;
    char *end;
    n->n = strtoll(s, &end, 10);
    if (end == s)
        die("invalid argument `%s' to `%s'", s);
    (void)opt;
    n->s = end;     // 単位の文字（-size）
}

static Node *parse_or(void);

static Node *parse_primary(void)
{
    if (pos >= ntok)
        die("%s", "expected an expression");
    const char *t = tok[pos++];
    Node *n;
    if (!strcmp(t, "(")) {
        n = parse_or();
        if (pos >= ntok || strcmp(tok[pos], ")"))
            die("%s", "expected `)'");
        pos++;
        return n;
    }
    if (!strcmp(t, "!") || !strcmp(t, "-not")) {
        n = node(N_NOT);
        n->l = parse_primary();
        return n;
    }
    if (!strcmp(t, "-name") || !strcmp(t, "-iname") || !strcmp(t, "-path") || !strcmp(t, "-ipath") ||
        !strcmp(t, "-wholename") || !strcmp(t, "-iwholename")) {
        n = node(!strcmp(t, "-name") ? N_NAME : !strcmp(t, "-iname") ? N_INAME
                 : t[1] == 'i' ? N_IPATH : N_PATH);
        n->s = need_arg(t);
        return n;
    }
    if (!strcmp(t, "-regex") || !strcmp(t, "-iregex")) {
        n = node(N_REGEX);
        char pat[PATH_MAX + 4];
        snprintf(pat, sizeof pat, "^(%s)$", need_arg(t));   // 全体に合うこと（GNU と同じ）
        if (regcomp(&n->re, pat, REG_EXTENDED | REG_NOSUB | (t[1] == 'i' ? REG_ICASE : 0)))
            die("invalid regular expression `%s'", pat);
        return n;
    }
    if (!strcmp(t, "-type")) {
        n = node(N_TYPE);
        const char *a = need_arg(t);
        if (!strchr("fdlbcps", a[0]) || a[1])
            die("Unknown argument to -type: %s", a);
        n->type = a[0];
        return n;
    }
    if (!strcmp(t, "-size")) {
        n = node(N_SIZE);
        parse_num(n, need_arg(t), t);
        switch (*n->s) {
        case 'c': n->unit = 1; break;
        case 'w': n->unit = 2; break;
        case 'k': n->unit = 1024; break;
        case 'M': n->unit = 1024 * 1024; break;
        case 'G': n->unit = 1024LL * 1024 * 1024; break;
        case 'b': case '\0': n->unit = 512; break;
        default: die("invalid -size type `%s'", n->s);
        }
        return n;
    }
    if (!strcmp(t, "-empty"))
        return node(N_EMPTY);
    if (!strcmp(t, "-newer")) {
        n = node(N_NEWER);
        const char *f = need_arg(t);
        struct stat st;
        if (stat(f, &st) != 0) {
            fprintf(stderr, "find: '%s': %s\n", f, strerror(errno));
            exit(1);
        }
        n->t = st.st_mtime;
        return n;
    }
    if (!strcmp(t, "-mtime") || !strcmp(t, "-mmin")) {
        n = node(t[2] == 't' ? N_MTIME : N_MMIN);
        parse_num(n, need_arg(t), t);
        return n;
    }
    if (!strcmp(t, "-true"))
        return node(N_TRUE);
    if (!strcmp(t, "-false"))
        return node(N_FALSE);
    if (!strcmp(t, "-print") || !strcmp(t, "-print0") || !strcmp(t, "-printf")) {
        has_action = true;
        n = node(t[6] == '0' ? N_PRINT0 : t[6] == 'f' ? N_PRINTF : N_PRINT);
        if (n->kind == N_PRINTF)
            n->s = need_arg(t);
        return n;
    }
    if (!strcmp(t, "-delete")) {
        has_action = true;
        depth_first = true;
        return node(N_DELETE);
    }
    if (!strcmp(t, "-prune"))
        return node(N_PRUNE);
    if (!strcmp(t, "-quit"))
        return node(N_QUIT);
    if (!strcmp(t, "-exec") || !strcmp(t, "-execdir") || !strcmp(t, "-ok")) {
        has_action = true;
        n = node(N_EXEC);
        int start = pos;
        while (pos < ntok && strcmp(tok[pos], ";") &&
               !(!strcmp(tok[pos], "+") && pos > start && !strcmp(tok[pos - 1], "{}")))
            pos++;
        if (pos >= ntok)
            die("missing argument to `%s'", t);
        if (!strcmp(tok[pos], "+")) {
            n->kind = N_EXECPLUS;
            if (nexecs < 64)
                execs[nexecs++] = n;
        }
        n->argv = tok + start;
        n->argc = pos - start;
        if (n->argc == 0)
            die("missing argument to `%s'", t);
        pos++;
        return n;
    }
    // オプション（どこに書いてもよい。いつも真）
    if (!strcmp(t, "-maxdepth") || !strcmp(t, "-mindepth")) {
        long v = atol(need_arg(t));
        if (t[2] == 'a')
            max_depth = v;
        else
            min_depth = v;
        return node(N_TRUE);
    }
    if (!strcmp(t, "-depth") || !strcmp(t, "-d")) {
        depth_first = true;
        return node(N_TRUE);
    }
    if (!strcmp(t, "-xdev") || !strcmp(t, "-mount") || !strcmp(t, "-follow") || !strcmp(t, "-noleaf") ||
        !strcmp(t, "-ignore_readdir_race"))
        return node(N_TRUE);
    if (!strcmp(t, "-regextype")) {
        need_arg(t);
        return node(N_TRUE);
    }
    die("unknown predicate `%s'", t);
    return nullptr;
}

static bool starts_primary(void)
{
    return pos < ntok && strcmp(tok[pos], "-o") && strcmp(tok[pos], "-or") && strcmp(tok[pos], ")") &&
           strcmp(tok[pos], ",");
}

static Node *parse_and(void)
{
    Node *l = parse_primary();
    while (starts_primary()) {
        if (!strcmp(tok[pos], "-a") || !strcmp(tok[pos], "-and"))
            pos++;
        Node *n = node(N_AND);
        n->l = l;
        n->r = parse_primary();
        l = n;
    }
    return l;
}

static Node *parse_or(void)
{
    Node *l = parse_and();
    while (pos < ntok && (!strcmp(tok[pos], "-o") || !strcmp(tok[pos], "-or"))) {
        pos++;
        Node *n = node(N_OR);
        n->l = l;
        n->r = parse_and();
        l = n;
    }
    return l;
}

// シェルの ' で囲む（system() に渡す）
static void quote_into(char **buf, size_t *len, size_t *cap, const char *s)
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

static int run_cmd(char **argv, int argc, const char *path, char **acc, int nacc)
{
    char *cmd = nullptr;
    size_t len = 0, cap = 0;
    for (int i = 0; i < argc; i++) {
        if (path && strstr(argv[i], "{}")) {
            // 語の中の {} を名前に置き換える（GNU と同じ）
            char buf[PATH_MAX * 2] = "";
            const char *p = argv[i], *q;
            size_t o = 0;
            while ((q = strstr(p, "{}")) != nullptr && o < sizeof buf - 1) {
                o += (size_t)snprintf(buf + o, sizeof buf - o, "%.*s%s", (int)(q - p), p, path);
                p = q + 2;
            }
            snprintf(buf + o, sizeof buf - o, "%s", p);
            quote_into(&cmd, &len, &cap, buf);
        } else if (acc && !strcmp(argv[i], "{}")) {
            for (int k = 0; k < nacc; k++)
                quote_into(&cmd, &len, &cap, acc[k]);
        } else {
            quote_into(&cmd, &len, &cap, argv[i]);
        }
    }
    fflush(stdout);
    int r = system(cmd);
    free(cmd);
    return r == -1 ? -1 : WIFEXITED(r) ? WEXITSTATUS(r) : 1;
}

static void flush_plus(Node *n)
{
    if (!n->nacc)
        return;
    if (run_cmd(n->argv, n->argc, nullptr, n->acc, n->nacc) != 0)
        status = 1;
    for (int k = 0; k < n->nacc; k++)
        free(n->acc[k]);
    n->nacc = 0;
}

static void print_fmt(const char *f, const char *path, const char *start, const struct stat *st, int depth)
{
    const char *base = strrchr(path, '/');
    base = base && base[1] ? base + 1 : path;
    for (; *f; f++) {
        if (*f == '\\' && f[1]) {
            f++;
            putchar(*f == 'n' ? '\n' : *f == 't' ? '\t' : *f == '0' ? '\0' : *f == '\\' ? '\\' : *f);
            continue;
        }
        if (*f != '%' || !f[1]) {
            putchar(*f);
            continue;
        }
        f++;
        switch (*f) {
        case 'p': fputs(path, stdout); break;
        case 'f': fputs(base, stdout); break;
        case 'h': {
            const char *sl = strrchr(path, '/');
            if (!sl)
                putchar('.');
            else
                printf("%.*s", sl == path ? 1 : (int)(sl - path), path);
            break;
        }
        case 'P': {
            size_t l = strlen(start);
            const char *r = !strncmp(path, start, l) ? path + l : path;
            if (*r == '/')
                r++;
            fputs(r, stdout);
            break;
        }
        case 's': printf("%lld", (long long)st->st_size); break;
        case 'd': printf("%d", depth); break;
        case 'y': putchar(S_ISDIR(st->st_mode) ? 'd' : 'f'); break;
        case 'm': printf("%o", st->st_mode & 07777); break;
        case 'k': printf("%lld", ((long long)st->st_blocks * 512 + 1023) / 1024); break;
        case 'T':
        case 't': {
            if (*f == 'T' && f[1]) {
                f++;
                char fmt[3] = {'%', *f, 0}, buf[64];
                struct tm tm;
                localtime_r(&st->st_mtime, &tm);
                strftime(buf, sizeof buf, fmt, &tm);
                fputs(buf, stdout);
            } else {
                char buf[64];
                struct tm tm;
                localtime_r(&st->st_mtime, &tm);
                strftime(buf, sizeof buf, "%a %b %e %H:%M:%S.0000000000 %Y", &tm);
                fputs(buf, stdout);
            }
            break;
        }
        case '%': putchar('%'); break;
        default: putchar('%'); putchar(*f); break;
        }
    }
}

static bool dir_empty(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return false;
    struct dirent *e;
    bool empty = true;
    while ((e = readdir(d)) != nullptr)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            empty = false;
            break;
        }
    closedir(d);
    return empty;
}

static bool num_cmp(const Node *n, long long v)
{
    return n->cmp < 0 ? v < n->n : n->cmp > 0 ? v > n->n : v == n->n;
}

static bool prune;

static bool eval(Node *n, const char *path, const char *start, const struct stat *st, int depth)
{
    const char *base = strrchr(path, '/');
    base = base && base[1] ? base + 1 : path;
    switch (n->kind) {
    case N_AND: return eval(n->l, path, start, st, depth) && eval(n->r, path, start, st, depth);
    case N_OR: return eval(n->l, path, start, st, depth) || eval(n->r, path, start, st, depth);
    case N_NOT: return !eval(n->l, path, start, st, depth);
    case N_TRUE: return true;
    case N_FALSE: return false;
    case N_NAME: return fnmatch(n->s, base, 0) == 0;
    case N_INAME: return fnmatch(n->s, base, FNM_CASEFOLD) == 0;
    case N_PATH: return fnmatch(n->s, path, 0) == 0;
    case N_IPATH: return fnmatch(n->s, path, FNM_CASEFOLD) == 0;
    case N_REGEX: return regexec(&n->re, path, 0, nullptr, 0) == 0;
    case N_TYPE: return n->type == 'd' ? S_ISDIR(st->st_mode) : n->type == 'f' ? S_ISREG(st->st_mode)
                        : n->type == 'l' ? S_ISLNK(st->st_mode) : false;
    case N_SIZE: {
        long long units = (st->st_size + n->unit - 1) / n->unit;     // 切り上げ（GNU と同じ）
        return num_cmp(n, units);
    }
    case N_EMPTY: return S_ISDIR(st->st_mode) ? dir_empty(path) : S_ISREG(st->st_mode) && st->st_size == 0;
    case N_NEWER: return st->st_mtime > n->t;
    case N_MTIME: return num_cmp(n, (long long)((now - st->st_mtime) / 86400));
    case N_MMIN: {
        long long m = (long long)(now - st->st_mtime);
        m = (m + 59) / 60;     // 切り上げた分（GNU と同じ）
        return num_cmp(n, m);
    }
    case N_PRINT: printf("%s\n", path); return true;
    case N_PRINT0: printf("%s%c", path, '\0'); return true;
    case N_PRINTF: print_fmt(n->s, path, start, st, depth); return true;
    case N_EXEC: return run_cmd(n->argv, n->argc, path, nullptr, 0) == 0;
    case N_EXECPLUS:
        if (n->nacc == n->capacc) {
            n->capacc = n->capacc ? n->capacc * 2 : 64;
            n->acc = realloc(n->acc, (size_t)n->capacc * sizeof(char *));
        }
        n->acc[n->nacc++] = strdup(path);
        if (n->nacc >= 1000)
            flush_plus(n);
        return true;
    case N_DELETE:
        if ((S_ISDIR(st->st_mode) ? rmdir(path) : unlink(path)) != 0) {
            fprintf(stderr, "find: cannot delete '%s': %s\n", path, strerror(errno));
            status = 1;
            return false;
        }
        return true;
    case N_PRUNE: prune = true; return true;
    case N_QUIT:
        // その場で終わる（ためた -exec + は動かす。GNU と同じ）
        for (int k = 0; k < nexecs; k++)
            flush_plus(execs[k]);
        fflush(stdout);
        exit(status);
    }
    return false;
}

static Node *expr;

static void visit(const char *path, const char *start, int depth)
{
    if (quit_now)
        return;
    struct stat st;
    if (lstat(path, &st) != 0) {
        fprintf(stderr, "find: '%s': %s\n", path, strerror(errno));
        status = 1;
        return;
    }
    bool here = depth >= min_depth;
    prune = false;
    if (!depth_first && here)
        eval(expr, path, start, &st, depth);
    bool descend = S_ISDIR(st.st_mode) && !prune && (max_depth < 0 || depth < max_depth);
    if (descend && !quit_now) {
        DIR *d = opendir(path);
        if (!d) {
            fprintf(stderr, "find: '%s': %s\n", path, strerror(errno));
            status = 1;
        } else {
            char **names = nullptr;
            size_t n = 0, cap = 0;
            struct dirent *e;
            while ((e = readdir(d)) != nullptr) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                    continue;
                if (n == cap) {
                    cap = cap ? cap * 2 : 32;
                    names = realloc(names, cap * sizeof(char *));
                }
                names[n++] = strdup(e->d_name);
            }
            closedir(d);
            size_t pl = strlen(path);
            for (size_t i = 0; i < n; i++) {
                char child[PATH_MAX];
                snprintf(child, sizeof child, "%s%s%s", path, pl && path[pl - 1] == '/' ? "" : "/", names[i]);
                visit(child, start, depth + 1);
                free(names[i]);
            }
            free(names);
        }
    }
    if (depth_first && here && !quit_now)
        eval(expr, path, start, &st, depth);
}

int main(int argc, char **argv)
{
    int i = 1;
    while (i < argc && (!strcmp(argv[i], "-H") || !strcmp(argv[i], "-L") || !strcmp(argv[i], "-P")))
        i++;
    int pstart = i;
    while (i < argc && (argv[i][0] != '-' || !argv[i][1]) && strcmp(argv[i], "(") && strcmp(argv[i], "!"))
        i++;
    int npaths = i - pstart;
    tok = argv + i;
    ntok = argc - i;
    pos = 0;
    now = time(nullptr);
    Node *e = ntok ? parse_or() : node(N_TRUE);
    if (pos < ntok)
        die("paths must precede expression: `%s'", tok[pos]);
    if (!has_action) {
        Node *a = node(N_AND);
        a->l = e;
        a->r = node(N_PRINT);
        e = a;
    }
    expr = e;
    if (npaths == 0)
        visit(".", ".", 0);
    for (int k = pstart; k < pstart + npaths; k++)
        visit(argv[k], argv[k], 0);
    for (int k = 0; k < nexecs; k++)
        flush_plus(execs[k]);
    return status;
}
