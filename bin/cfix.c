// cfix: C のソースの、直し方のわかる誤りを直す（2027-01-01）
//   cfix [-n] [コンパイラのオプション…] FILE.c
//
// コンパイラが誤りに付ける「直し方」（-fdiagnostics-parseable-fixits。GCC と同じ形の fix-it: の行）を読み、FILE.c を直して
// コンパイルし直すことを、誤りがなくなるまで 1 つずつ繰り返す。直した所は 1 つずつ出す。元のファイルは FILE.c.orig に残す。
// -n は、直さずに何をするかだけ出す。終わりの値: 0 コンパイルが通る、1 まだ誤りがある（直せない）、2 使い方などの誤り。
//
// 直すのは FILE.c だけ（読み込んだヘッダーは触らない）。足りない } は、足す場所が決められないので直さない。
// Monocs では run -n、ほかでは $CC（なければ cc）-fsyntax-only を使うので、Linux の GCC・Clang でも動く。

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { MAX_ROUNDS = 100, MAX_FIXES = 64 };

typedef struct {
    int line, col, line2, col2;     // [line:col, line2:col2) を text に（1 からのバイト）
    char text[256];
} Fix;

static char *command;       // コンパイルのコマンド（ファイルの名前の手前まで）
static char work[4096];     // 直している途中のもの（同じフォルダ。#include "…" が同じに見えるように）

static void die(const char *what)
{
    fprintf(stderr, "cfix: %s: %s\n", what, strerror(errno));
    if (work[0])
        unlink(work);
    exit(2);
}

// シェルの引数 1 つとして s を足す
static void add_word(char **p, const char *s)
{
    size_t old = *p ? strlen(*p) : 0, n = old + 4;
    for (const char *q = s; *q; q++)
        n += *q == '\'' ? 4 : 1;
    char *r = realloc(*p, n);
    if (!r)
        die("memory");
    char *w = r + old;
    *w++ = ' ';
    *w++ = '\'';
    for (; *s; s++) {
        if (*s == '\'') {
            memcpy(w, "'\\''", 4);
            w += 4;
        } else {
            *w++ = *s;
        }
    }
    *w++ = '\'';
    *w = '\0';
    *p = r;
}

static char *read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        die(path);
    size_t cap = 65536, n = 0;
    char *b = malloc(cap);
    for (size_t r; b && (r = fread(b + n, 1, cap - n - 1, f)) > 0;) {
        n += r;
        if (cap - n < 2)
            b = realloc(b, cap *= 2);
    }
    if (!b || ferror(f))
        die(path);
    fclose(f);
    b[n] = '\0';
    *len = n;
    return b;
}

static void write_all(const char *path, const char *b, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        die(path);
    bool bad = fwrite(b, 1, len, f) != len;
    if (fclose(f) != 0 || bad)
        die(path);
}

// fix-it:"FILE":{L:C-L:C}:"TEXT" の行。work についてのものなら true
static bool parse_fix(const char *s, Fix *x)
{
    if (strncmp(s, "fix-it:\"", 8))
        return false;
    s += 8;
    size_t n = strlen(work);
    if (strncmp(s, work, n) || strncmp(s + n, "\":{", 3))
        return false;
    int used = 0;
    if (sscanf(s + n + 3, "%d:%d-%d:%d}:\"%n", &x->line, &x->col, &x->line2, &x->col2, &used) != 4 || !used)
        return false;
    s += n + 3 + used;
    size_t k = 0;
    for (; *s && *s != '"'; s++) {
        char c = *s;
        if (c == '\\' && s[1]) {
            c = *++s;
            if (c == 'n')
                c = '\n';
            else if (c == 't')
                c = '\t';
            else if (c >= '0' && c <= '7')
                return false;       // 8 進の書き方（ASCII でない文字）は扱わない
        }
        if (k + 1 >= sizeof x->text)
            return false;
        x->text[k++] = c;
    }
    x->text[k] = '\0';
    return *s == '"';
}

// work をコンパイルする。通れば 0。直し方を fixes に（*n 個）、誤りの最初の行を first に
static int compile(Fix *fixes, int *n, char *first, size_t first_size)
{
    char *cmd = strdup(command);
    if (!cmd)
        die("memory");
    add_word(&cmd, work);
    size_t k = strlen(cmd);
    cmd = realloc(cmd, k + 32);
    if (!cmd)
        die("memory");
    strcpy(cmd + k, " 2>&1 >/dev/null </dev/null");
    FILE *p = popen(cmd, "r");
    if (!p)
        die("popen");
    char line[4096];
    *n = 0;
    first[0] = '\0';
    int errors = 0;     // 直すのは最初の誤りだけ（後のものは、前の誤りの巻き添えで、直し方もまちがっていることがある）
    while (fgets(line, sizeof line, p)) {
        if (!strncmp(line, "fix-it:", 7)) {
            if (errors == 1 && *n < MAX_FIXES && parse_fix(line, &fixes[*n]))
                ++*n;
        } else if (strstr(line, " error: ") && !errors++) {
            snprintf(first, first_size, "%s", line);
        }
    }
    free(cmd);
    return pclose(p);
}

// line:col の位置（なければ -1）
static long offset_of(const char *b, size_t len, int line, int col)
{
    size_t i = 0;
    for (int l = 1; l < line; l++) {
        while (i < len && b[i] != '\n')
            i++;
        if (i == len)
            return l + 1 == line && col == 1 ? (long)len : -1;
        i++;
    }
    for (int c = 1; c < col; c++, i++)
        if (i >= len || b[i] == '\n')
            return -1;
    return (long)i;
}

static void show(const char *path, const Fix *x, const char *old, long oldlen)
{
    printf("%s:%d:%d: ", path, x->line, x->col);
    size_t n = strlen(x->text);
    if (n && x->text[n - 1] == '\n')
        printf("added the line %.*s\n", (int)n - 1, x->text);
    else if (!oldlen)
        printf("added '%s'\n", x->text);
    else if (!n)
        printf("removed '%.*s'\n", (int)oldlen, old);
    else
        printf("changed '%.*s' to '%s'\n", (int)oldlen, old, x->text);
}

// 後ろのものから順に当てる。直した数（前に直した所と同じなら、進んでいないので 0）
static int apply(const char *path, char **b, size_t *len, Fix *fixes, int n)
{
    static Fix last;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (fixes[j].line > fixes[i].line || (fixes[j].line == fixes[i].line && fixes[j].col > fixes[i].col)) {
                Fix t = fixes[i];
                fixes[i] = fixes[j];
                fixes[j] = t;
            }
    int done = 0;
    long limit = (long)*len + 1;    // これより後ろは、もう直した
    for (int i = 0; i < n; i++) {
        Fix *x = &fixes[i];
        long from = offset_of(*b, *len, x->line, x->col), to = offset_of(*b, *len, x->line2, x->col2);
        if (from < 0 || to < from || to > limit || !strcmp(x->text, "}"))
            continue;
        if (!memcmp(x, &last, offsetof(Fix, text)) && !strcmp(x->text, last.text))
            continue;
        size_t add = strlen(x->text), tail = *len - (size_t)to;
        show(path, x, *b + from, to - from);
        char *r = malloc((size_t)from + add + tail + 1);
        if (!r)
            die("memory");
        memcpy(r, *b, (size_t)from);
        memcpy(r + from, x->text, add);
        memcpy(r + from + add, *b + to, tail + 1);
        free(*b);
        *b = r;
        *len = (size_t)from + add + tail;
        limit = from;
        last = *x;
        done++;
    }
    return done;
}

int main(int argc, char **argv)
{
    bool dry = false;
    const char *path = NULL;
#ifdef __MONOCS__
    command = strdup("run -n -fdiagnostics-parseable-fixits");
#else
    const char *cc = getenv("CC");
    command = strdup(cc && *cc ? cc : "cc");
    add_word(&command, "-fsyntax-only");
    add_word(&command, "-fdiagnostics-parseable-fixits");
#endif
    for (int i = 1; i < argc; i++) {
        size_t n = strlen(argv[i]);
        if (!strcmp(argv[i], "-n"))
            dry = true;
        else if (argv[i][0] == '-' && n > 1)
            add_word(&command, argv[i]);
        else if (n > 2 && !strcmp(argv[i] + n - 2, ".c") && !path)
            path = argv[i];
        else
            path = "";
    }
    if (!path || !*path) {
        fprintf(stderr, "usage: cfix [-n] [compiler options] FILE.c\n"
                        "Repairs the mistakes the compiler knows how to repair (-n: only show them).\n"
                        "The old file is kept as FILE.c.orig.\n");
        return 2;
    }
    size_t len, len0;
    char *b = read_all(path, &len);
    char *orig = malloc(len + 1);
    if (!orig)
        die("memory");
    memcpy(orig, b, len + 1);
    len0 = len;

    const char *slash = strrchr(path, '/');
    int dir = slash ? (int)(slash - path) + 1 : 0;
    snprintf(work, sizeof work, "%.*s.cfix-%d.c", dir, path, (int)getpid());
    static Fix fixes[MAX_FIXES];
    char first[4096];
    int total = 0, status = 0, n;
    for (int round = 0;; round++) {
        write_all(work, b, len);
        status = compile(fixes, &n, first, sizeof first);
        if (!status || !n || round == MAX_ROUNDS)
            break;
        int k = apply(path, &b, &len, fixes, n);
        if (!k)
            break;
        total += k;
    }
    unlink(work);
    size_t skip = strlen(work);
    work[0] = '\0';

    if (total && !dry) {
        char keep[4096];
        snprintf(keep, sizeof keep, "%s.orig", path);
        write_all(keep, orig, len0);
        write_all(path, b, len);
    }
    if (status) {
        // 途中のファイルの名前を、元の名前に直して出す
        const char *e = strchr(first, ':');
        if (e && (size_t)(e - first) == skip)
            fprintf(stderr, "%s%s", path, e);
        else
            fputs(first, stderr);
        fprintf(stderr, "cfix: %s: not repaired%s\n", path, total ? " completely" : "");
    } else if (!total) {
        printf("%s: nothing to repair\n", path);
    } else if (dry) {
        printf("%s: %d repair%s possible; nothing was written (-n)\n", path, total, total == 1 ? "" : "s");
    } else {
        printf("%s: it compiles now (%d repair%s; the old file is %s.orig)\n", path, total, total == 1 ? "" : "s", path);
    }
    return status ? 1 : 0;
}
