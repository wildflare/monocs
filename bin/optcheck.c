// optcheck: プログラムを、最適化ありとなしで動かして、結果が同じかを比べる（2027-01-01）
//   optcheck [コンパイラのオプション…] FILE.c|DIR [引数…]
//
// 比べるのは標準出力と終わりの値。違えば、初めに違う行を出し、最適化を 1 つずつ切って、どれを切ると同じになるかを調べる。
// 違いの原因は、たいていプログラムの誤り（初期化していない変数、配列の外、型の違うポインタでの読み書き、符号付きの
// あふれ）。コンパイラの誤りのこともある。標準入力は、端末でなければ読んでおいて、毎回同じものを渡す。
// 終わりの値: 0 同じ、1 違う、2 動かせない・毎回違うので比べられない。
//
// Monocs では run（最適化なしは run -g）、ほかでは $CC（なければ cc）の -O2 と -O0 を使う（引数はファイル 1 つだけ）。

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __MONOCS__
#define TMP "/dev/tmp/optcheck"
#else
#define TMP "/tmp/optcheck"
#endif

static char *options, *target;      // コンパイラのオプション、ファイルと引数（シェルの書き方で）
static char in_file[64];

static void die(const char *what)
{
    fprintf(stderr, "optcheck: %s: %s\n", what, strerror(errno));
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

static void name_of(char *buf, size_t size, const char *which) { snprintf(buf, size, TMP "-%d-%s", (int)getpid(), which); }

static const char *const all[] = {"in", "plain", "opt", "again", "try", "exe"};

// 一時ファイルを先に作っておく（Monocs の /dev/tmp のファイルは、作ったプログラムの終わりに消える。system() の中の
// リダイレクトで作ると、戻ったときにはもうない）
static void prepare(void)
{
    char name[64];
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
        name_of(name, sizeof name, all[i]);
        FILE *f = fopen(name, "wb");
        if (!f || fclose(f) != 0)
            die(name);
    }
}

static void cleanup(void)
{
    char name[64];
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) {
        name_of(name, sizeof name, all[i]);
        unlink(name);
    }
}

// オプション flags を足して動かし、標準出力を which に。終わりの値を返す（コンパイルできなければ -1）
static int run(const char *flags, const char *which)
{
    char out[64];
    name_of(out, sizeof out, which);
    size_t n = strlen(options) + strlen(target) + strlen(flags) + 512;
    char *cmd = malloc(n);
    if (!cmd)
        die("memory");
#ifdef __MONOCS__
    snprintf(cmd, n, "run -n %s%s%s >/dev/null", flags, options, target);
    if (system(cmd) != 0)
        return -1;
    snprintf(cmd, n, "run %s%s%s >%s <%s", flags, options, target, out, in_file);
#else
    char exe[64];
    name_of(exe, sizeof exe, "exe");
    const char *cc = getenv("CC");
    snprintf(cmd, n, "%s %s%s -o %s%s -lm", cc && *cc ? cc : "cc", flags, options, exe, target);
    if (system(cmd) != 0)
        return -1;
    snprintf(cmd, n, "%s >%s <%s", exe, out, in_file);
#endif
    int r = system(cmd);
    free(cmd);
    return WIFEXITED(r) ? WEXITSTATUS(r) : 128 + WTERMSIG(r);
}

// 2 つの標準出力の、初めに違う行（同じなら 0）。a・b にその行
static long first_diff(const char *x, const char *y, char *a, char *b, int size)
{
    char name[64];
    name_of(name, sizeof name, x);
    FILE *f = fopen(name, "rb");
    name_of(name, sizeof name, y);
    FILE *g = fopen(name, "rb");
    if (!f || !g)
        die(name);
    long line = 1, r = 0;
    int k = 0, c, d;
    do {
        c = getc(f);
        d = getc(g);
        if (c != d) {       // 行の頭から出し直す
            fseek(f, -(long)(k + (c != EOF)), SEEK_CUR);
            fseek(g, -(long)(k + (d != EOF)), SEEK_CUR);
            if (!fgets(a, size, f))
                strcpy(a, "(the output ends here)");
            if (!fgets(b, size, g))
                strcpy(b, "(the output ends here)");
            a[strcspn(a, "\n")] = b[strcspn(b, "\n")] = '\0';
            r = line;
            break;
        }
        k++;
        if (c == '\n') {
            line++;
            k = 0;
        }
    } while (c != EOF);
    fclose(f);
    fclose(g);
    return r;
}

static bool same(int r1, const char *x, int r2, const char *y)
{
    char a[2], b[2];
    return r1 == r2 && !first_diff(x, y, a, b, sizeof a);
}

int main(int argc, char **argv)
{
    int i = 1;
    options = strdup("");
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++)
        add_word(&options, argv[i]);
    if (i == argc) {
        fprintf(stderr, "usage: optcheck [compiler options] FILE.c|DIR [ARGS...]\n"
                        "Runs the program with and without optimization and compares the output.\n");
        return 2;
    }
    const char *what = argv[i];
#ifndef __MONOCS__
    argc = i + 1;
#endif
    for (; i < argc; i++)
        add_word(&target, argv[i]);
    atexit(cleanup);
    prepare();
    if (isatty(0)) {
        strcpy(in_file, "/dev/null");
    } else {
        name_of(in_file, sizeof in_file, "in");
        FILE *f = fopen(in_file, "wb");
        if (!f)
            die(in_file);
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof buf, stdin)) > 0;)
            fwrite(buf, 1, n, f);
        if (fclose(f) != 0)
            die(in_file);
    }
#ifdef __MONOCS__
    const char *plain = "-g", *opt = "";
#else
    const char *plain = "-O0", *opt = "-O2";
#endif
    int r0 = run(plain, "plain");
    int r1 = r0 < 0 ? -1 : run(opt, "opt");
    if (r1 < 0) {
        fprintf(stderr, "optcheck: %s does not compile\n", what);
        return 2;
    }
    if (same(r0, "plain", r1, "opt")) {
        printf("%s: the same with and without optimization (exit status %d)\n", what, r0);
        return 0;
    }
    // 動かすたびに違うプログラム（時刻・乱数など）は比べられない
    int r2 = run(opt, "again"), r3 = run(plain, "try");
    if (!same(r1, "opt", r2, "again") || !same(r0, "plain", r3, "try")) {
        printf("%s: the output changes from run to run, so it cannot be compared\n", what);
        return 2;
    }
    char a[200], b[200];
    long line = first_diff("plain", "opt", a, b, sizeof a);
    printf("%s: DIFFERENT with and without optimization\n", what);
    if (line)
        printf("  line %ld, without: %s\n  line %ld, with   : %s\n", line, a, line, b);
    if (r0 != r1)
        printf("  exit status: %d without, %d with\n", r0, r1);
    static const char *const tries[][2] = {
        {"-ffp-contract=off", "a*b + c is rounded once instead of twice; the last digits may differ, and that is allowed"},
        {"-fno-strict-aliasing", "the program probably reads memory through a pointer of another type (use memcpy)"},
        {"-fno-tree-vectorize", "look at the loops shown by -fopt-info"},
        {"-fno-unroll-loops", "look at the loops, such as an index outside its array"},
        {"-fno-schedule-insns2", "the order of the instructions matters; look for uninitialized variables"},
    };
    bool found = false;
    for (size_t t = 0; t < sizeof tries / sizeof *tries; t++) {
        char flags[64];
        snprintf(flags, sizeof flags, "%s %s", opt, tries[t][0]);
        int r = run(flags, "try");
        if (r >= 0 && same(r0, "plain", r, "try")) {
            printf("  the same again with %s: %s\n", tries[t][0], tries[t][1]);
            found = true;
        }
    }
    if (!found)
        printf("  look for uninitialized variables, an index outside its array and signed overflow\n");
    return 1;
}
