// grep [-ivnclrFE] [-e] PATTERN [FILE...]: パターンに合う行を出す。ファイルがなければ stdin（パイプ・<）。
// Monocs に付いてくるアプリ（/bin）（grep で動く）。画面に出すときは、合ったところを色付けする（GNU の --color=auto）。
//
//   -i 大文字・小文字を区別しない  -v 合わない行  -n 行番号  -c 数だけ  -l ファイル名だけ
//   -r ディレクトリの中も（ファイルがなければ .）  -F パターンをそのままの文字列として  -E 拡張の書き方
//
//   -e PATTERN パターンを足す（どれかに合えばよい。何度でも）
//
// パターンの書き方は GNU grep と同じ（regcomp に渡す。monocs_regex.h）: 基本形では \| \( \) \{ \} \+ \?、
// -E では | ( ) { } + ? が記号。\w \s \< \> \b、[[:alpha:]] も使える。\1 などの後方参照は、Monocs では使えない。
#define _GNU_SOURCE
#include <dirent.h>
#include <locale.h>
#include <monocs_regex.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define COLOR_MATCH "\x1b[01;31m"
#define COLOR_FILE  "\x1b[35m"
#define COLOR_LINE  "\x1b[32m"
#define COLOR_SEP   "\x1b[36m"
#define COLOR_END   "\x1b[m"

static regex_t *res;        // パターン（-e・改行で分けたもの）
static int nres;
static bool match_all;      // 空のパターン（どの行にも合う）
static bool opt_i, opt_v, opt_n, opt_c, opt_l, opt_r, opt_F, opt_E, color, show_name;

// パターン 1 つ（n 文字）を足す。書き方の誤りは知らせて終わる
static void add_pattern(const char *p, size_t n)
{
    if (n == 0) {
        match_all = true;
        return;
    }
    char *e;
    if (opt_F) {
        // そのままの文字列: 記号になる文字に \ を付ける
        e = malloc(n * 2 + 1);
        size_t k = 0;
        for (size_t i = 0; e && i < n; i++) {
            if (strchr("\\.[]*^$(){}|+?", p[i]))
                e[k++] = '\\';
            e[k++] = p[i];
        }
        if (e)
            e[k] = '\0';
    } else {
#ifdef __MONOCS__
        // regcomp に後方参照がなく、\1 が文字の 1 になってしまうので、黙って違う答えを出さずに断る
        for (size_t i = 0; i + 1 < n; i++) {
            if (p[i] == '\\' && p[++i] >= '1' && p[i] <= '9') {
                fprintf(stderr, "grep: %.*s: back-references are not supported\n", (int)n, p);
                exit(2);
            }
        }
#endif
        e = monocs_to_ere(p, n, opt_E);
    }
    regex_t *grown = realloc(res, sizeof *res * (size_t)(nres + 1));
    if (!e || !grown) {
        fprintf(stderr, "grep: memory exhausted\n");
        exit(2);
    }
    res = grown;
    int r = regcomp(&res[nres], e, REG_EXTENDED | (opt_i ? REG_ICASE : 0));
    if (r) {
        char msg[128];
        regerror(r, &res[nres], msg, sizeof msg);
        fprintf(stderr, "grep: %.*s: %s\n", (int)n, p, msg);
        exit(2);
    }
    nres++;
    free(e);
}

// 改行で分けたパターンの並び（GNU と同じく、どれかに合えばよい）
static void add_patterns(const char *p)
{
    for (const char *nl; (nl = strchr(p, '\n')); p = nl + 1)
        add_pattern(p, (size_t)(nl - p));
    add_pattern(p, strlen(p));
}

static bool line_matches(const char *line)
{
    if (match_all)
        return true;
    for (int i = 0; i < nres; i++)
        if (regexec(&res[i], line, 0, nullptr, 0) == 0)
            return true;
    return false;
}

// line の from から後ろで最初に合うところ（同じところなら長いもの）。空の一致は飛ばす。なければ false
static bool search(const char *line, const char *from, const char **ms, const char **me)
{
    for (; *from; from++) {
        const char *s = nullptr, *e = nullptr;
        for (int i = 0; i < nres; i++) {
            regmatch_t m;
            if (regexec(&res[i], from, 1, &m, from > line ? REG_NOTBOL : 0) != 0)
                continue;
            const char *a = from + m.rm_so, *b = from + m.rm_eo;
            if (!s || a < s || (a == s && b > e))
                s = a, e = b;
        }
        if (!s)
            return false;
        if (e > s) {
            *ms = s;
            *me = e;
            return true;
        }
        from = s;
        if (!*from)
            return false;
    }
    return false;
}

static void print_prefix(const char *name, long lineno)
{
    if (show_name)
        printf(color ? COLOR_FILE "%s" COLOR_END COLOR_SEP ":" COLOR_END : "%s:", name);
    if (opt_n)
        printf(color ? COLOR_LINE "%ld" COLOR_END COLOR_SEP ":" COLOR_END : "%ld:", lineno);
}

static void print_line(const char *line)
{
    if (!color || opt_v) {
        printf("%s\n", line);
        return;
    }
    const char *p = line, *ms, *me;
    while (search(line, p, &ms, &me)) {
        fwrite(p, 1, (size_t)(ms - p), stdout);
        printf(COLOR_MATCH);
        fwrite(ms, 1, (size_t)(me - ms), stdout);
        printf(COLOR_END);
        p = me;
    }
    printf("%s\n", p);
}

// 1 つのファイル（f）を調べる。合う行があれば true
static bool grep_file(FILE *f, const char *name)
{
    char *line = nullptr;
    size_t cap = 0;
    ssize_t len;
    long lineno = 0, count = 0;
    while ((len = getline(&line, &cap, f)) >= 0) {
        lineno++;
        if (len > 0 && line[len - 1] == '\n')
            line[--len] = '\0';
        if (len > 0 && line[len - 1] == '\r')
            line[--len] = '\0';
        if (memchr(line, '\0', (size_t)len)) {
            // NUL を含む: バイナリのファイル（GNU と同じく、合ったことだけを知らせる）
            bool hit = line_matches(line) != opt_v;
            if (hit && !opt_c && !opt_l) {
                printf("Binary file %s matches\n", name);
                free(line);
                return true;
            }
            count += hit;
            continue;
        }
        if (line_matches(line) == opt_v)
            continue;
        count++;
        if (opt_l)
            break;
        if (!opt_c) {
            print_prefix(name, lineno);
            print_line(line);
        }
    }
    free(line);
    if (opt_c) {
        if (show_name)
            printf(color ? COLOR_FILE "%s" COLOR_END COLOR_SEP ":" COLOR_END : "%s:", name);
        printf("%ld\n", count);
    }
    if (opt_l && count)
        printf(color ? COLOR_FILE "%s" COLOR_END "\n" : "%s\n", name);
    return count > 0;
}

static int grep_path(const char *path, bool *any)
{
    if (!strcmp(path, "-")) {
        if (grep_file(stdin, "(standard input)"))
            *any = true;
        return 0;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        fprintf(stderr, "grep: %s: No such file or directory\n", path);
        return 2;
    }
    if (S_ISDIR(st.st_mode)) {
        if (!opt_r) {
            fprintf(stderr, "grep: %s: Is a directory\n", path);
            return 0;
        }
        DIR *d = opendir(path);
        if (!d)
            return 2;
        int status = 0;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
                continue;
            char sub[1024];
            snprintf(sub, sizeof(sub), "%s/%s", strcmp(path, "/") ? path : "", e->d_name);
            int r = grep_path(sub, any);
            if (r > status)
                status = r;
        }
        closedir(d);
        return status;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "grep: %s: cannot open\n", path);
        return 2;
    }
    if (grep_file(f, path))
        *any = true;
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");     // 日本語も 1 文字として合わせる
    const char **pats = malloc(sizeof *pats * (size_t)(argc + 1));     // -e のもの
    int npats = 0, o;
    if (!pats)
        return 2;
    while ((o = getopt(argc, argv, "ivnclrRFEGe:")) != -1) {
        switch (o) {
        case 'i': opt_i = true; break;
        case 'v': opt_v = true; break;
        case 'n': opt_n = true; break;
        case 'c': opt_c = true; break;
        case 'l': opt_l = true; break;
        case 'r': case 'R': opt_r = true; break;
        case 'F': opt_F = true; break;
        case 'E': opt_E = true; break;
        case 'G': opt_E = opt_F = false; break;
        case 'e': pats[npats++] = optarg; break;
        default:
            fprintf(stderr, "usage: grep [-ivnclrFE] [-e] PATTERN [FILE...]\n");
            return 2;
        }
    }
    int i = optind;
    if (npats == 0) {
        if (i == argc) {
            fprintf(stderr, "usage: grep [-ivnclrFE] [-e] PATTERN [FILE...]\n");
            return 2;
        }
        pats[npats++] = argv[i++];
    }
    for (int k = 0; k < npats; k++)
        add_patterns(pats[k]);
    color = isatty(1);
    bool any = false;
    int status = 0;
    if (i == argc && !opt_r) {
        if (grep_file(stdin, "(standard input)"))
            any = true;
    } else {
        show_name = opt_r || argc - i > 1;
        if (i == argc)
            status = grep_path(".", &any);
        for (; i < argc; i++) {
            int r = grep_path(argv[i], &any);
            if (r > status)
                status = r;
        }
    }
    return status ? status : any ? 0 : 1;
}
