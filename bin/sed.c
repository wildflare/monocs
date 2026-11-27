// sed [-n] [-e SCRIPT] [-f FILE] [-i[SUFFIX]] [-E|-r] [-s] [-z] [SCRIPT] [FILE...]: 流れの編集（GNU sed と同じ書き方。
// 2026-11-27）。番地: N、$、/RE/（\cREc も、I で大文字・小文字を問わない）、FIRST~STEP、A,B、A,+N、A,~N、0,/RE/、!。
// 命令: { } = a i c d D F g G h H l n N p P q Q r R w W s t T b : x y z #。
// s の印: g p N I w FILE。置き換えの \1〜\9 & \n \L \U \l \u \E。
// 正規表現は基本形（BRE。GNU の \+ \? \| \w \W \s \S も）を拡張形（ERE）に書き直してから regcomp に渡す
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <regex.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- 文字列 ----
typedef struct {
    char *s;
    size_t n, cap;
} Str;

static void str_reserve(Str *b, size_t need)
{
    if (need + 1 > b->cap) {
        b->cap = (need + 1) * 2;
        b->s = realloc(b->s, b->cap);
    }
}
static void str_add(Str *b, const char *s, size_t n)
{
    str_reserve(b, b->n + n);
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}
static void str_addc(Str *b, char c)
{
    str_add(b, &c, 1);
}
static void str_set(Str *b, const char *s, size_t n)
{
    b->n = 0;
    str_add(b, s, n);
}

static void die(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "sed: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

// ---- 正規表現 ----
static bool ere;            // -E
static regex_t *last_re;

// GNU の BRE（・ERE）を、regcomp の ERE に書き直す
static char *to_ere(const char *p, size_t n)
{
    Str o = {0};
    str_reserve(&o, n * 2 + 8);
    o.n = 0;
    o.s[0] = '\0';
    bool start = true;      // 正規表現・グループ・| の始め（BRE の * はここでは文字）
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (c == '[') {
            // かっこ式はそのまま写す（] が最初なら文字）
            size_t j = i + 1;
            if (j < n && p[j] == '^')
                j++;
            if (j < n && p[j] == ']')
                j++;
            while (j < n && p[j] != ']') {
                if (p[j] == '[' && j + 1 < n && (p[j + 1] == ':' || p[j + 1] == '.' || p[j + 1] == '=')) {
                    char close = p[j + 1];
                    j += 2;
                    while (j + 1 < n && !(p[j] == close && p[j + 1] == ']'))
                        j++;
                    j += 2;
                } else {
                    j++;
                }
            }
            str_add(&o, p + i, (j < n ? j + 1 : n) - i);
            i = j < n ? j : n;
            start = false;
            continue;
        }
        if (c == '\\' && i + 1 < n) {
            char d = p[++i];
            switch (d) {
            case 'n': str_addc(&o, '\n'); break;
            case 't': str_addc(&o, '\t'); break;
            case 'w': str_add(&o, "[[:alnum:]_]", 12); break;
            case 'W': str_add(&o, "[^[:alnum:]_]", 13); break;
            case 's': str_add(&o, "[[:space:]]", 11); break;
            case 'S': str_add(&o, "[^[:space:]]", 12); break;
            case '(': case ')': case '{': case '}': case '|': case '+': case '?':
                if (ere) {
                    str_addc(&o, '\\');
                    str_addc(&o, d);
                } else {
                    str_addc(&o, d);    // BRE の \( は ERE の (
                    start = d == '(' || d == '|';
                    continue;
                }
                break;
            default:
                if (d >= '1' && d <= '9') {
                    str_addc(&o, '\\');
                    str_addc(&o, d);
                } else if (strchr(".[]*^$\\/&", d) || !isalnum((unsigned char)d)) {
                    str_addc(&o, '\\');
                    str_addc(&o, d);
                } else {
                    str_addc(&o, d);
                }
            }
            start = false;
            continue;
        }
        if (!ere && strchr("(){}|+?", c)) {
            // BRE では文字
            str_addc(&o, '\\');
            str_addc(&o, c);
            start = false;
            continue;
        }
        if (c == '*' && start) {
            str_add(&o, "\\*", 2);
            start = false;
            continue;
        }
        if (!ere && c == '^' && !start) {
            str_add(&o, "\\^", 2);
            continue;
        }
        if (!ere && c == '$' && i + 1 < n && !(p[i + 1] == '\\' && i + 2 < n && (p[i + 2] == ')' || p[i + 2] == '|'))) {
            str_add(&o, "\\$", 2);
            continue;
        }
        str_addc(&o, c);
        start = c == '^' && start;
        if (ere && (c == '(' || c == '|'))
            start = true;
    }
    return o.s;
}

static regex_t *compile_re(const char *p, size_t n, bool icase)
{
    if (n == 0)
        return nullptr;     // 前に使ったもの（動かすときに決める。GNU と同じ）
    char *e = to_ere(p, n);
    regex_t *re = malloc(sizeof(regex_t));
    int r = regcomp(re, e, REG_EXTENDED | (icase ? REG_ICASE : 0));
    if (r) {
        char msg[128];
        regerror(r, re, msg, sizeof msg);
        die("-e expression #1, char 0: %s", msg);
    }
    free(e);
    return re;
}

static regex_t *use_re(regex_t *re)
{
    if (re)
        last_re = re;
    if (!last_re)
        die("no previous regular expression");
    return last_re;
}

// ---- 命令 ----
enum { A_NONE, A_LINE, A_LAST, A_RE, A_STEP, A_ZERO };
typedef struct {
    int kind;
    long n, step;
    regex_t *re;
} Addr;

typedef struct Cmd {
    Addr a1, a2;
    int a2kind;             // 0 = 1 つだけ、1 = A,B、2 = A,+N、3 = A,~N
    bool neg;
    char op;
    // 範囲の様子
    bool in_range;
    long range_end;
    // 中身
    char *text;             // a i c の文、ラベル、ファイルの名前
    regex_t *re;            // s
    char *repl;
    size_t repl_len;
    bool g, p, icase;
    long nth;
    FILE *wfile;
    int exit_code;
    int jump;               // b t T と { の行き先（命令の番号）
    unsigned char ymap[256];
} Cmd;

static Cmd *cmds;
static int ncmds, capcmds;

// ---- 書いたファイル（w）は名前ごとに 1 つ ----
static struct {
    char *name;
    FILE *f;
} wfiles[32];
static int nwfiles;

static FILE *open_w(const char *name)
{
    for (int i = 0; i < nwfiles; i++)
        if (!strcmp(wfiles[i].name, name))
            return wfiles[i].f;
    FILE *f = !strcmp(name, "/dev/stdout") ? stdout : !strcmp(name, "/dev/stderr") ? stderr : fopen(name, "w");
    if (!f)
        die("couldn't open file %s: %s", name, strerror(errno));
    if (nwfiles < 32) {
        wfiles[nwfiles].name = strdup(name);
        wfiles[nwfiles++].f = f;
    }
    return f;
}

// ---- 読み解き ----
static Str script;
static size_t sp;

static int peek(void)
{
    return sp < script.n ? (unsigned char)script.s[sp] : EOF;
}
static int next(void)
{
    return sp < script.n ? (unsigned char)script.s[sp++] : EOF;
}
static void skip_ws(void)
{
    while (peek() == ' ' || peek() == '\t')
        sp++;
}

// 区切りの文字 delim まで読む（\delim は delim、\n は改行）。regex: かっこ式の中の delim は区切りにしない
static char *read_delim(int delim, size_t *len, bool regex)
{
    Str o = {0};
    str_reserve(&o, 16);
    o.s[0] = '\0';
    o.n = 0;
    int c;
    bool bracket = false;
    while ((c = next()) != EOF) {
        if (c == '\\') {
            int d = next();
            if (d == EOF)
                break;
            if (d == delim && delim != '\n')
                str_addc(&o, (char)d);
            else if (d == 'n' && !regex)
                str_addc(&o, '\n');
            else {
                str_addc(&o, '\\');
                str_addc(&o, (char)d);
            }
            continue;
        }
        if (regex && c == '[' && !bracket) {
            bracket = true;
            str_addc(&o, (char)c);
            if (peek() == '^')
                str_addc(&o, (char)next());
            if (peek() == ']')
                str_addc(&o, (char)next());
            continue;
        }
        if (bracket && c == ']') {
            bracket = false;
            str_addc(&o, (char)c);
            continue;
        }
        if (c == delim && !bracket) {
            *len = o.n;
            return o.s;
        }
        if (c == '\n' && !bracket && delim != '\n')
            die("-e expression #1, char %zu: unterminated `s' command", sp);
        str_addc(&o, (char)c);
    }
    die("-e expression #1, char %zu: unterminated address regex", sp);
    return nullptr;
}

static bool read_addr(Addr *a)
{
    int c = peek();
    if (c >= '0' && c <= '9') {
        long v = 0;
        while (peek() >= '0' && peek() <= '9')
            v = v * 10 + (next() - '0');
        if (peek() == '~') {
            next();
            long s = 0;
            while (peek() >= '0' && peek() <= '9')
                s = s * 10 + (next() - '0');
            a->kind = A_STEP;
            a->n = v;
            a->step = s;
            return true;
        }
        a->kind = v == 0 ? A_ZERO : A_LINE;
        a->n = v;
        return true;
    }
    if (c == '$') {
        next();
        a->kind = A_LAST;
        return true;
    }
    if (c == '/' || c == '\\') {
        next();
        int d = c == '/' ? '/' : next();
        size_t len;
        char *re = read_delim(d, &len, true);
        bool icase = false;
        while (peek() == 'I' || peek() == 'M') {
            if (next() == 'I')
                icase = true;
        }
        a->kind = A_RE;
        a->re = compile_re(re, len, icase);
        free(re);
        return true;
    }
    return false;
}

// a i c の文（GNU の 1 行の形 "a TEXT" と、昔の形 "a\" 改行 TEXT）
static char *read_text(void)
{
    skip_ws();
    if (peek() == '\\') {
        next();
        skip_ws();
        if (peek() == '\n')
            next();
    }
    Str o = {0};
    str_reserve(&o, 16);
    o.n = 0;
    o.s[0] = '\0';
    int c;
    while ((c = next()) != EOF) {
        if (c == '\\') {
            int d = next();
            if (d == EOF)
                break;
            str_addc(&o, d == 't' ? '\t' : (char)d);
            continue;
        }
        if (c == '\n')
            break;
        str_addc(&o, (char)c);
    }
    return o.s;
}

static char *read_label(void)
{
    skip_ws();
    Str o = {0};
    str_reserve(&o, 8);
    o.n = 0;
    o.s[0] = '\0';
    while (peek() != EOF && peek() != '\n' && peek() != ';' && peek() != '}')
        str_addc(&o, (char)next());
    while (o.n && (o.s[o.n - 1] == ' ' || o.s[o.n - 1] == '\t'))
        o.s[--o.n] = '\0';
    return o.s;
}

static char *read_filename(void)
{
    skip_ws();
    Str o = {0};
    str_reserve(&o, 8);
    o.n = 0;
    o.s[0] = '\0';
    while (peek() != EOF && peek() != '\n')
        str_addc(&o, (char)next());
    return o.s;
}

static Cmd *new_cmd(void)
{
    if (ncmds == capcmds) {
        capcmds = capcmds ? capcmds * 2 : 32;
        cmds = realloc(cmds, (size_t)capcmds * sizeof(Cmd));
    }
    Cmd *c = &cmds[ncmds++];
    memset(c, 0, sizeof *c);
    c->jump = -1;
    return c;
}

static int open_braces[256], nopen;

static void parse(void)
{
    for (;;) {
        while (peek() == ' ' || peek() == '\t' || peek() == '\n' || peek() == ';')
            next();
        if (peek() == EOF)
            break;
        if (peek() == '#') {
            while (peek() != EOF && peek() != '\n')
                next();
            continue;
        }
        Cmd *c = new_cmd();
        int idx = ncmds - 1;
        if (read_addr(&c->a1)) {
            skip_ws();
            if (peek() == ',') {
                next();
                skip_ws();
                if (peek() == '+' || peek() == '~') {
                    c->a2kind = next() == '+' ? 2 : 3;
                    long v = 0;
                    while (peek() >= '0' && peek() <= '9')
                        v = v * 10 + (next() - '0');
                    c->a2.n = v;
                } else if (read_addr(&c->a2)) {
                    c->a2kind = 1;
                } else {
                    die("-e expression #1, char %zu: unexpected `,'", sp);
                }
            }
        }
        skip_ws();
        while (peek() == '!') {
            next();
            c->neg = true;
            skip_ws();
        }
        int op = next();
        if (op == EOF)
            die("-e expression #1, char %zu: missing command", sp);
        c->op = (char)op;
        switch (op) {
        case '{':
            if (nopen == 256)
                die("too many {");
            open_braces[nopen++] = idx;
            continue;
        case '}':
            if (!nopen)
                die("-e expression #1, char %zu: unexpected `}'", sp);
            cmds[open_braces[--nopen]].jump = idx;  // 番地が合わなければ } の後へ
            break;
        case '=': case 'd': case 'D': case 'g': case 'G': case 'h': case 'H': case 'l': case 'n': case 'N':
        case 'p': case 'P': case 'x': case 'z': case 'F':
            break;
        case 'q': case 'Q':
            skip_ws();
            while (peek() >= '0' && peek() <= '9')
                c->exit_code = c->exit_code * 10 + (next() - '0');
            break;
        case 'a': case 'i': case 'c':
            c->text = read_text();
            continue;
        case ':':
            if (c->a1.kind)
                die(": doesn't want any addresses");
            c->text = read_label();
            if (!*c->text)
                die("\":\" lacks a label");
            break;
        case 'b': case 't': case 'T':
            c->text = read_label();
            break;
        case 'r': case 'R': case 'w': case 'W':
            c->text = read_filename();
            if (op == 'w' || op == 'W')
                c->wfile = open_w(c->text);
            continue;
        case 's': {
            int d = next();
            if (d == EOF || d == '\n' || d == '\\')
                die("-e expression #1, char %zu: unterminated `s' command", sp);
            size_t rl, pl;
            char *re = read_delim(d, &rl, true);
            // 置き換えの文字はそのまま（\ は後で解く）
            Str o = {0};
            str_reserve(&o, 16);
            o.n = 0;
            int ch;
            for (;;) {
                ch = next();
                if (ch == EOF)
                    die("-e expression #1, char %zu: unterminated `s' command", sp);
                if (ch == '\\') {
                    int e = next();
                    if (e == d) {
                        str_addc(&o, (char)e);
                    } else if (e == '\n') {
                        str_addc(&o, '\n');
                    } else {
                        str_addc(&o, '\\');
                        str_addc(&o, (char)e);
                    }
                    continue;
                }
                if (ch == d)
                    break;
                str_addc(&o, (char)ch);
            }
            pl = o.n;
            c->repl = o.s ? o.s : strdup("");
            c->repl_len = pl;
            for (;;) {
                int f = peek();
                if (f == 'g') {
                    next();
                    c->g = true;
                } else if (f == 'p') {
                    next();
                    c->p = true;
                } else if (f == 'I' || f == 'i') {
                    next();
                    c->icase = true;
                } else if (f == 'm' || f == 'M' || f == 'e') {
                    next();
                } else if (f >= '0' && f <= '9') {
                    long v = 0;
                    while (peek() >= '0' && peek() <= '9')
                        v = v * 10 + (next() - '0');
                    if (!v)
                        die("-e expression #1, char %zu: number option to `s' command may not be zero", sp);
                    c->nth = v;
                } else if (f == 'w') {
                    next();
                    char *name = read_filename();
                    c->wfile = open_w(name);
                    free(name);
                    break;
                } else {
                    break;
                }
            }
            c->re = compile_re(re, rl, c->icase);
            free(re);
            break;
        }
        case 'y': {
            int d = next();
            size_t l1, l2;
            char *s1 = read_delim(d, &l1, false), *s2 = read_delim(d, &l2, false);
            // \\ を 1 つに
            Str a = {0}, b = {0};
            for (size_t k = 0; k < l1; k++)
                str_addc(&a, s1[k] == '\\' && k + 1 < l1 ? s1[++k] : s1[k]);
            for (size_t k = 0; k < l2; k++)
                str_addc(&b, s2[k] == '\\' && k + 1 < l2 ? s2[++k] : s2[k]);
            if (a.n != b.n)
                die("-e expression #1, char %zu: strings for `y' command are different lengths", sp);
            for (int k = 0; k < 256; k++)
                c->ymap[k] = (unsigned char)k;
            for (size_t k = 0; k < a.n; k++)
                c->ymap[(unsigned char)a.s[k]] = (unsigned char)b.s[k];
            free(s1);
            free(s2);
            free(a.s);
            free(b.s);
            break;
        }
        default:
            die("-e expression #1, char %zu: unknown command: `%c'", sp, op);
        }
        skip_ws();
        if (peek() == '#') {
            while (peek() != EOF && peek() != '\n')
                next();
        }
        int e = peek();
        if (e != EOF && e != '\n' && e != ';' && e != '}')
            die("-e expression #1, char %zu: extra characters after command", sp + 1);
    }
    if (nopen)
        die("-e expression #1, char 0: unmatched `{'");
    // ラベルを番号に
    for (int i = 0; i < ncmds; i++) {
        Cmd *c = &cmds[i];
        if (c->op != 'b' && c->op != 't' && c->op != 'T')
            continue;
        if (!*c->text) {
            c->jump = ncmds;    // 終わりへ
            continue;
        }
        c->jump = -2;
        for (int k = 0; k < ncmds; k++)
            if (cmds[k].op == ':' && !strcmp(cmds[k].text, c->text))
                c->jump = k;
        if (c->jump == -2) {
            fprintf(stderr, "sed: can't find label for jump to `%s'\n", c->text);
            exit(4);    // GNU と同じ値
        }
    }
}

// ---- 入力 ----
static char **files;
static int nfiles, cur_file = -1;
static FILE *in;
static bool separate, in_place, quiet, zero;
static const char *suffix;
static char eol = '\n';
static long lineno;
static Str next_line;
static bool have_next, next_eol;
static FILE *out;
static char *out_tmp;
static const char *cur_name = "-";
static int exit_status;

static bool open_next_file(void)
{
    for (;;) {
        if (in && in != stdin)
            fclose(in);
        in = nullptr;
        cur_file++;
        if (nfiles == 0 && cur_file == 0) {
            in = stdin;
            cur_name = "-";
            return true;
        }
        if (cur_file >= nfiles)
            return false;
        cur_name = files[cur_file];
        if (!strcmp(files[cur_file], "-") && !in_place) {
            in = stdin;
            return true;
        }
        in = fopen(files[cur_file], "r");
        if (!in) {
            fprintf(stderr, "sed: can't read %s: %s\n", files[cur_file], strerror(errno));
            exit_status = 2;
            continue;
        }
        return true;
    }
}

static void begin_output(void)
{
    if (!in_place) {
        out = stdout;
        return;
    }
    size_t l = strlen(cur_name) + 16;
    out_tmp = malloc(l);
    snprintf(out_tmp, l, "%s.sedtmp", cur_name);
    out = fopen(out_tmp, "w");
    if (!out)
        die("couldn't open temporary file %s: %s", out_tmp, strerror(errno));
}

static void end_output(void)
{
    if (!in_place || !out_tmp)
        return;
    fclose(out);
    if (suffix && *suffix) {
        char bak[PATH_MAX];
        if (strchr(suffix, '*')) {
            // * はファイルの名前（GNU と同じ）
            size_t o = 0;
            for (const char *p = suffix; *p && o < sizeof bak - 1; p++) {
                if (*p == '*')
                    o += (size_t)snprintf(bak + o, sizeof bak - o, "%s", cur_name);
                else
                    bak[o++] = *p;
            }
            bak[o < sizeof bak ? o : sizeof bak - 1] = '\0';
        } else {
            snprintf(bak, sizeof bak, "%s%s", cur_name, suffix);
        }
        rename(cur_name, bak);
    }
    rename(out_tmp, cur_name);
    free(out_tmp);
    out_tmp = nullptr;
}

// 1 行読む（ファイルをまたいで。-s・-i ならファイルごと）。has_eol: 改行で終わっていた
static bool raw_read(Str *b, bool *has_eol)
{
    for (;;) {
        if (!in) {
            if (!open_next_file())
                return false;
            if (separate || in_place)
                return false;   // ファイルの切れ目（呼ぶ側で次のファイルを始める）
        }
        int c;
        b->n = 0;
        str_reserve(b, 64);
        bool got = false;
        while ((c = fgetc(in)) != EOF) {
            got = true;
            if (c == eol) {
                *has_eol = true;
                b->s[b->n] = '\0';
                return true;
            }
            str_addc(b, (char)c);
        }
        if (got) {
            *has_eol = false;
            b->s[b->n] = '\0';
            return true;
        }
        if (in != stdin)
            fclose(in);
        in = nullptr;
        if (separate || in_place) {
            return false;
        }
        if (!open_next_file())
            return false;
    }
}

static bool read_line(Str *b, bool *has_eol)
{
    if (!have_next)
        return false;
    str_set(b, next_line.s, next_line.n);
    *has_eol = next_eol;
    have_next = raw_read(&next_line, &next_eol);
    lineno++;
    return true;
}

static bool is_last(void)
{
    return !have_next;
}

// ---- 実行 ----
static Str pat, hold;
static bool pat_eol = true;
static Str append_q;        // a・r で行の後に出すもの
static bool quit_now;

// 改行のない最後の行を出した後に、さらに出すものがあれば、先に改行を足す（GNU と同じ）
static FILE *missing_eol;

static void emit(FILE *f, const char *s, size_t n, bool with_eol)
{
    if (missing_eol == f) {
        fputc(eol, f);
        missing_eol = nullptr;
    }
    fwrite(s, 1, n, f);
    if (with_eol)
        fputc(eol, f);
    else
        missing_eol = f;
}

static bool match_addr(Addr *a)
{
    switch (a->kind) {
    case A_LINE: return lineno == a->n;
    case A_LAST: return is_last();
    case A_RE: return regexec(use_re(a->re), pat.s, 0, nullptr, 0) == 0;
    case A_STEP: return a->step <= 0 ? lineno == a->n : lineno >= a->n && (lineno - a->n) % a->step == 0;
    case A_ZERO: return false;
    }
    return false;
}

static bool selected(Cmd *c)
{
    bool r;
    if (!c->a1.kind) {
        r = true;
    } else if (!c->a2kind) {
        r = match_addr(&c->a1);
    } else if (c->in_range) {
        r = true;
        switch (c->a2kind) {
        case 1:
            if (c->a2.kind == A_LINE) {
                if (lineno >= c->a2.n)
                    c->in_range = false;
                if (lineno > c->a2.n)
                    r = false, c->in_range = false;
            } else if (match_addr(&c->a2)) {
                c->in_range = false;
            }
            break;
        case 2:
        case 3:
            if (lineno >= c->range_end)
                c->in_range = false;
            break;
        }
    } else if (c->a1.kind == A_ZERO ? (lineno == 1 && !(c->a1.kind = 0) && false) : match_addr(&c->a1)) {
        r = true;
        c->in_range = true;
        if (c->a2kind == 1) {
            if (c->a2.kind == A_LINE && c->a2.n <= lineno)
                c->in_range = false;
            if (c->a2.kind == A_LAST && is_last())
                c->in_range = false;
        } else if (c->a2kind == 2) {
            c->range_end = lineno + c->a2.n;
            if (c->a2.n == 0)
                c->in_range = false;
        } else {
            c->range_end = c->a2.n > 0 ? ((lineno + c->a2.n - 1) / c->a2.n) * c->a2.n : lineno;
            if (c->range_end <= lineno)
                c->in_range = false;
        }
    } else {
        r = false;
    }
    return r != c->neg;
}

// 0,/re/: 1 行目から始まっていて、1 行目で /re/ に合えばそこで終わる
static bool selected_zero(Cmd *c)
{
    if (!c->in_range && lineno == 1) {
        c->in_range = true;
    }
    bool r = c->in_range;
    if (c->in_range && match_addr(&c->a2))
        c->in_range = false;
    return r != c->neg;
}

// 置き換えの文字列を組み立てる（\1〜\9 & と、\L \U \l \u \E の大文字・小文字）
static void build_repl(Str *o, const Cmd *c, const char *subject, const regmatch_t *m)
{
    int mode = 0;           // 0 そのまま、'L' 'U'
    int one = 0;            // 'l' 'u'（次の 1 文字）
#define PUTC(ch)                                                                            \
    do {                                                                                    \
        char _ch = (ch);                                                                    \
        if (one) {                                                                          \
            _ch = (char)(one == 'u' ? toupper((unsigned char)_ch) : tolower((unsigned char)_ch)); \
            one = 0;                                                                        \
        } else if (mode == 'U') {                                                           \
            _ch = (char)toupper((unsigned char)_ch);                                        \
        } else if (mode == 'L') {                                                           \
            _ch = (char)tolower((unsigned char)_ch);                                        \
        }                                                                                   \
        str_addc(o, _ch);                                                                   \
    } while (0)
    for (size_t i = 0; i < c->repl_len; i++) {
        char ch = c->repl[i];
        if (ch == '&') {
            for (regoff_t k = m[0].rm_so; k < m[0].rm_eo; k++)
                PUTC(subject[k]);
            continue;
        }
        if (ch == '\\' && i + 1 < c->repl_len) {
            char d = c->repl[++i];
            if (d >= '0' && d <= '9') {
                int g = d - '0';
                if (m[g].rm_so >= 0)
                    for (regoff_t k = m[g].rm_so; k < m[g].rm_eo; k++)
                        PUTC(subject[k]);
                continue;
            }
            switch (d) {
            case 'n': PUTC('\n'); break;
            case 't': PUTC('\t'); break;
            case 'L': case 'U': mode = d; one = 0; break;
            case 'l': case 'u': one = d; break;
            case 'E': mode = 0; one = 0; break;
            case '&': PUTC('&'); break;
            default: PUTC(d); break;
            }
            continue;
        }
        PUTC(ch);
    }
#undef PUTC
}

static bool do_subst(Cmd *c)
{
    regex_t *re = use_re(c->re);
    regmatch_t m[10];
    Str o = {0};
    str_reserve(&o, pat.n + 16);
    o.n = 0;
    size_t off = 0;
    long count = 0;
    bool did = false;
    while (off <= pat.n) {
        int flags = off ? REG_NOTBOL : 0;
        if (regexec(re, pat.s + off, 10, m, flags) != 0)
            break;
        count++;
        size_t so = off + (size_t)m[0].rm_so, eo = off + (size_t)m[0].rm_eo;
        bool take = c->nth ? count >= c->nth : true;
        str_add(&o, pat.s + off, so - off);
        if (take) {
            // m を pat の中の位置に
            regmatch_t mm[10];
            for (int k = 0; k < 10; k++) {
                mm[k].rm_so = m[k].rm_so >= 0 ? m[k].rm_so + (regoff_t)off : -1;
                mm[k].rm_eo = m[k].rm_eo >= 0 ? m[k].rm_eo + (regoff_t)off : -1;
            }
            build_repl(&o, c, pat.s, mm);
            did = true;
        } else {
            str_add(&o, pat.s + so, eo - so);
        }
        if (eo == so) {
            // 空に合ったら 1 文字進める
            if (so < pat.n)
                str_addc(&o, pat.s[so]);
            off = eo + 1;
        } else {
            off = eo;
        }
        if (take && !c->g)
            break;
    }
    if (!did) {
        free(o.s);
        return false;
    }
    if (off < pat.n)
        str_add(&o, pat.s + off, pat.n - off);
    free(pat.s);
    pat = o;
    if (!pat.s) {
        str_reserve(&pat, 1);
        pat.s[0] = '\0';
    }
    return true;
}

static void out_prep(void)
{
    if (missing_eol == out) {
        fputc(eol, out);
        missing_eol = nullptr;
    }
}

static void list_line(void)
{
    out_prep();
    // l: 見えない文字を \ の形で、69 文字で折り返す（GNU と同じ）
    int col = 0;
    for (size_t i = 0; i < pat.n; i++) {
        unsigned char ch = (unsigned char)pat.s[i];
        char buf[8];
        switch (ch) {
        case '\\': strcpy(buf, "\\\\"); break;
        case '\a': strcpy(buf, "\\a"); break;
        case '\b': strcpy(buf, "\\b"); break;
        case '\f': strcpy(buf, "\\f"); break;
        case '\n': strcpy(buf, "\\n"); break;
        case '\r': strcpy(buf, "\\r"); break;
        case '\t': strcpy(buf, "\\t"); break;
        case '\v': strcpy(buf, "\\v"); break;
        default:
            if (isprint(ch))
                buf[0] = (char)ch, buf[1] = '\0';
            else
                snprintf(buf, sizeof buf, "\\%03o", ch);
        }
        int w = (int)strlen(buf);
        if (col + w > 69) {
            fputs("\\\n", out);
            col = 0;
        }
        fputs(buf, out);
        col += w;
    }
    fputs("$\n", out);
}

static void flush_append(void)
{
    if (append_q.n) {
        out_prep();
        fwrite(append_q.s, 1, append_q.n, out);
        append_q.n = 0;
    }
}

static void queue_file(const char *name)
{
    FILE *f = fopen(name, "r");
    if (!f)
        return;     // ないファイルは黙って飛ばす（GNU と同じ）
    char buf[4096];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0)
        str_add(&append_q, buf, r);
    fclose(f);
}

static FILE *rfile_line(const char *name)
{
    static struct {
        char *name;
        FILE *f;
    } rf[16];
    static int nrf;
    for (int i = 0; i < nrf; i++)
        if (!strcmp(rf[i].name, name))
            return rf[i].f;
    FILE *f = fopen(name, "r");
    if (nrf < 16) {
        rf[nrf].name = strdup(name);
        rf[nrf++].f = f;
    }
    return f;
}

// 1 つの周期。戻り値: true なら続ける
static bool cycle(void)
{
    bool tflag = false;
    bool autoprint = !quiet;
    int pc = 0;
restart:
    for (; pc < ncmds && !quit_now; pc++) {
        Cmd *c = &cmds[pc];
        if (c->op == '}' || c->op == ':')
            continue;
        bool sel = c->a1.kind == A_ZERO && c->a2kind == 1 ? selected_zero(c) : selected(c);
        if (!sel) {
            if (c->op == '{')
                pc = c->jump;
            continue;
        }
        switch (c->op) {
        case '{': break;
        case '=': out_prep(); fprintf(out, "%ld\n", lineno); break;
        case 'a':
            str_add(&append_q, c->text, strlen(c->text));
            str_addc(&append_q, '\n');
            break;
        case 'i': out_prep(); fprintf(out, "%s\n", c->text); break;
        case 'c':
            // 範囲なら終わりで 1 回
            if (!c->a2kind || !c->in_range || c->neg)
                out_prep(), fprintf(out, "%s\n", c->text);
            autoprint = false;
            goto end_cycle;
        case 'd': autoprint = false; goto end_cycle;
        case 'D': {
            char *nl = memchr(pat.s, '\n', pat.n);
            if (!nl) {
                autoprint = false;
                goto end_cycle;
            }
            size_t rest = pat.n - (size_t)(nl + 1 - pat.s);
            memmove(pat.s, nl + 1, rest);
            pat.n = rest;
            pat.s[pat.n] = '\0';
            flush_append();
            pc = 0;
            tflag = false;
            goto restart;   // 新しい行を読まずに最初から
        }
        case 'g': str_set(&pat, hold.s ? hold.s : "", hold.n); break;
        case 'G': str_addc(&pat, '\n'); str_add(&pat, hold.s ? hold.s : "", hold.n); break;
        case 'h': str_set(&hold, pat.s, pat.n); break;
        case 'H': str_addc(&hold, '\n'); str_add(&hold, pat.s, pat.n); break;
        case 'x': { Str t = pat; pat = hold; hold = t; if (!pat.s) str_set(&pat, "", 0); break; }
        case 'l': list_line(); break;
        case 'n':
            if (autoprint)
                emit(out, pat.s, pat.n, pat_eol);
            flush_append();
            if (!read_line(&pat, &pat_eol)) {
                autoprint = false;      // GNU: 次の行がなければ（POSIXLY_CORRECT でなければ）出して終わる
                quit_now = true;
                goto end_cycle;
            }
            break;
        case 'N': {
            Str nx = {0};
            bool e;
            if (!have_next) {
                // 次の行がない: GNU は今の行を出して終わる
                quit_now = true;
                goto end_cycle;
            }
            read_line(&nx, &e);
            str_addc(&pat, '\n');
            str_add(&pat, nx.s, nx.n);
            pat_eol = e;
            free(nx.s);
            break;
        }
        case 'p': emit(out, pat.s, pat.n, pat_eol); break;
        case 'P': {
            char *nl = memchr(pat.s, '\n', pat.n);
            emit(out, pat.s, nl ? (size_t)(nl - pat.s) : pat.n, true);
            break;
        }
        case 'q': exit_status = c->exit_code; quit_now = true; goto end_cycle;
        case 'Q': exit_status = c->exit_code; quit_now = true; autoprint = false; goto end_cycle;
        case 'r': queue_file(c->text); break;
        case 'R': {
            FILE *f = rfile_line(c->text);
            char *l = nullptr;
            size_t cap = 0;
            ssize_t r;
            if (f && (r = getline(&l, &cap, f)) > 0) {
                str_add(&append_q, l, (size_t)r);
                if (l[r - 1] != '\n')
                    str_addc(&append_q, '\n');
            }
            free(l);
            break;
        }
        case 'w': emit(c->wfile, pat.s, pat.n, true); fflush(c->wfile); break;
        case 'W': {
            char *nl = memchr(pat.s, '\n', pat.n);
            emit(c->wfile, pat.s, nl ? (size_t)(nl - pat.s) : pat.n, true);
            break;
        }
        case 's':
            if (do_subst(c)) {
                tflag = true;
                if (c->p)
                    emit(out, pat.s, pat.n, pat_eol);
                if (c->wfile) {
                    emit(c->wfile, pat.s, pat.n, true);
                    fflush(c->wfile);
                }
            }
            break;
        case 't':
            if (tflag) {
                tflag = false;
                pc = c->jump - 1;
            }
            break;
        case 'T':
            if (!tflag)
                pc = c->jump - 1;
            else
                tflag = false;
            break;
        case 'b': pc = c->jump - 1; break;
        case 'y':
            for (size_t k = 0; k < pat.n; k++)
                pat.s[k] = (char)c->ymap[(unsigned char)pat.s[k]];
            break;
        case 'z': pat.n = 0; pat.s[0] = '\0'; break;
        case 'F': out_prep(); fprintf(out, "%s\n", cur_name); break;
        }
    }
end_cycle:
    if (autoprint)
        emit(out, pat.s, pat.n, pat_eol || have_next);
    flush_append();
    return !quit_now;
}

static void run_stream(void)
{
    lineno = 0;
    for (int i = 0; i < ncmds; i++)
        cmds[i].in_range = false;
    have_next = raw_read(&next_line, &next_eol);
    while (!quit_now && read_line(&pat, &pat_eol))
        if (!cycle())
            break;
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"quiet", no_argument, nullptr, 'n'},
                                          {"silent", no_argument, nullptr, 'n'},
                                          {"expression", required_argument, nullptr, 'e'},
                                          {"file", required_argument, nullptr, 'f'},
                                          {"in-place", optional_argument, nullptr, 'i'},
                                          {"regexp-extended", no_argument, nullptr, 'E'},
                                          {"separate", no_argument, nullptr, 's'},
                                          {"null-data", no_argument, nullptr, 'z'},
                                          {"posix", no_argument, nullptr, 1},
                                          {"debug", no_argument, nullptr, 1},
                                          {}};
    bool have_script = false;
    int c;
    // スクリプトは -e・-f を読んだ順につなぐ（-E は後でも効くよう、先にオプションだけ見る）
    for (int k = 1; k < argc; k++) {
        if (!strcmp(argv[k], "--"))
            break;
        if (!strcmp(argv[k], "-E") || !strcmp(argv[k], "-r") || !strcmp(argv[k], "--regexp-extended"))
            ere = true;
        if (argv[k][0] == '-' && argv[k][1] != '-' && strpbrk(argv[k] + 1, "Er") && !strpbrk(argv[k] + 1, "efi"))
            ere = true;
    }
    while ((c = getopt_long(argc, argv, "ne:f:i::Ersz", longs, nullptr)) != -1) {
        switch (c) {
        case 'n': quiet = true; break;
        case 'e':
            str_add(&script, optarg, strlen(optarg));
            str_addc(&script, '\n');
            have_script = true;
            break;
        case 'f': {
            FILE *f = strcmp(optarg, "-") ? fopen(optarg, "r") : stdin;
            if (!f)
                die("couldn't open file %s: %s", optarg, strerror(errno));
            char buf[4096];
            size_t r;
            while ((r = fread(buf, 1, sizeof buf, f)) > 0)
                str_add(&script, buf, r);
            str_addc(&script, '\n');
            if (f != stdin)
                fclose(f);
            have_script = true;
            break;
        }
        case 'i': in_place = separate = true; suffix = optarg; break;
        case 'E': case 'r': ere = true; break;
        case 's': separate = true; break;
        case 'z': zero = true; eol = '\0'; break;
        case 1: break;
        default:
            fprintf(stderr, "Usage: sed [OPTION]... {script-only-if-no-other-script} [input-file]...\n");
            return 1;
        }
    }
    if (!have_script) {
        if (optind >= argc) {
            fprintf(stderr, "Usage: sed [OPTION]... {script-only-if-no-other-script} [input-file]...\n");
            return 1;
        }
        str_add(&script, argv[optind], strlen(argv[optind]));
        optind++;
    }
    if (script.n >= 2 && script.s[0] == '#' && script.s[1] == 'n' && (script.n == 2 || script.s[2] == '\n'))
        quiet = true;
    parse();
    files = argv + optind;
    nfiles = argc - optind;
    if (in_place && nfiles == 0)
        die("no input files");
    str_set(&hold, "", 0);
    str_set(&pat, "", 0);
    if (separate || in_place) {
        // ファイルごとに（行の番号・$ もファイルごと。-s は番号は通し…ではなく GNU もファイルごと）
        while (!quit_now && open_next_file()) {
            begin_output();
            run_stream();
            if (in_place && !quit_now) {
                end_output();
            } else if (in_place) {
                // q で止まったら、残りを写してから置き換える（GNU と同じ）
                if (have_next) {
                    emit(out, next_line.s, next_line.n, next_eol);
                    int ch;
                    while (in && (ch = fgetc(in)) != EOF)
                        fputc(ch, out);
                }
                end_output();
            }
            if (in && in != stdin) {
                fclose(in);
                in = nullptr;
            }
        }
    } else {
        out = stdout;
        if (open_next_file()) {
            // raw_read が in を使うので、開いたものから読む
            run_stream();
        }
    }
    fflush(stdout);
    for (int i = 0; i < nwfiles; i++)
        if (wfiles[i].f != stdout && wfiles[i].f != stderr)
            fclose(wfiles[i].f);
    return exit_status;
}
