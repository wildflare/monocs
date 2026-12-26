// sort [-bdfgihMnrsuVcCz] [-k KEYDEF]... [-t SEP] [-o FILE] [FILE...]: 行を並べる（GNU と同じ。2026-11-27）。
// 文字の比べはバイトの順（C.UTF-8 と同じ）。鍵の比べが同じなら行全体で比べる（-s・-u なら比べない）。
// -m（並んだものをまとめる）は、ふつうに並べる（結果は同じ）
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "closeout.h"

typedef struct {
    long sf, sc, ef, ec;    // 始めの欄・文字（1 から）、終わりの欄・文字（ef 0 = 行の終わり、ec 0 = 欄の終わり）
    bool skip_sb, skip_eb;  // b（始め・終わりの前の空白を飛ばす）
    bool d, f, g, h, i, M, n, r, V;
} Key;

#define MAXKEY 32
static Key keys[MAXKEY];
static int nkeys;
static Key global;
static int tab = -1;        // -t（-1 = 空白から空白でないものへの境目）
static bool stable, unique, check, check_quiet;
static char eol = '\n';

typedef struct {
    char *s;
    size_t len;
} Line;

static void die(const char *fmt, const char *arg)
{
    fprintf(stderr, "sort: ");
    fprintf(stderr, fmt, arg);
    fprintf(stderr, "\n");
    exit(2);
}

// 鍵の印（bdfgihMnrV）を読む。読んだら true
static bool key_flag(Key *k, char c)
{
    switch (c) {
    case 'b': k->skip_sb = k->skip_eb = true; return true;
    case 'd': k->d = true; return true;
    case 'f': k->f = true; return true;
    case 'g': k->g = true; return true;
    case 'h': k->h = true; return true;
    case 'i': k->i = true; return true;
    case 'M': k->M = true; return true;
    case 'n': k->n = true; return true;
    case 'r': k->r = true; return true;
    case 'V': k->V = true; return true;
    default: return false;
    }
}

static bool has_flags(const Key *k)
{
    return k->skip_sb || k->skip_eb || k->d || k->f || k->g || k->h || k->i || k->M || k->n || k->r || k->V;
}

static void parse_key(const char *s)
{
    if (nkeys == MAXKEY)
        die("%s", "too many keys");
    Key k = {0};
    char *end;
    k.sf = strtol(s, &end, 10);
    if (end == s || k.sf < 1)
        die("invalid number at field start: invalid count at start of '%s'", s);
    s = end;
    if (*s == '.') {
        k.sc = strtol(s + 1, &end, 10);
        if (k.sc < 1)
            die("character offset is zero: invalid field specification '%s'", s);
        s = end;
    }
    bool sb = false;
    for (; *s && *s != ','; s++) {
        if (*s == 'b')
            sb = true;
        else if (!key_flag(&k, *s))
            die("stray character in field spec: invalid field specification '%s'", s);
    }
    k.skip_sb = sb || k.skip_sb;
    k.skip_eb = false;
    if (*s == ',') {
        s++;
        k.ef = strtol(s, &end, 10);
        if (end == s || k.ef < 1)
            die("invalid number after ',': invalid count at start of '%s'", s);
        s = end;
        if (*s == '.') {
            k.ec = strtol(s + 1, &end, 10);
            s = end;
        }
        for (; *s; s++) {
            if (*s == 'b')
                k.skip_eb = true;
            else if (!key_flag(&k, *s))
                die("stray character in field spec: invalid field specification '%s'", s);
        }
    }
    if (sb)
        k.skip_sb = true;
    keys[nkeys++] = k;
}

static const char *skip_blanks(const char *p, const char *end)
{
    while (p < end && isblank((unsigned char)*p))
        p++;
    return p;
}

// 欄 f（1 から）の始まり
static const char *field_start(const char *p, const char *end, long f)
{
    for (long k = 1; k < f && p < end; k++) {
        if (tab >= 0) {
            while (p < end && *p != tab)
                p++;
            if (p < end)
                p++;
        } else {
            while (p < end && isblank((unsigned char)*p))
                p++;
            while (p < end && !isblank((unsigned char)*p))
                p++;
        }
    }
    return p;
}

// 欄 f の終わり（欄の後ろ）
static const char *field_end(const char *p, const char *end)
{
    if (tab >= 0) {
        while (p < end && *p != tab)
            p++;
    } else {
        while (p < end && isblank((unsigned char)*p))
            p++;
        while (p < end && !isblank((unsigned char)*p))
            p++;
    }
    return p;
}

static void key_range(const Key *k, const Line *l, const char **ks, const char **ke)
{
    const char *s = l->s, *end = l->s + l->len;
    const char *a = field_start(s, end, k->sf);
    if (k->skip_sb)
        a = skip_blanks(a, end);
    if (k->sc) {
        a += k->sc - 1;
        if (a > end)
            a = end;
    }
    const char *b = end;
    if (k->ef) {
        const char *fs = field_start(s, end, k->ef);
        if (k->ec) {
            if (k->skip_eb)
                fs = skip_blanks(fs, end);
            b = fs + k->ec;
            if (b > end)
                b = end;
        } else {
            b = field_end(fs, end);
        }
    }
    if (b < a)
        b = a;
    *ks = a;
    *ke = b;
}

// 数（-n）: 前の空白、符号、数字と小数点。文字のまま比べる（長い数でも誤差がない）
static int num_cmp(const char *a, const char *ae, const char *b, const char *be)
{
    a = skip_blanks(a, ae);
    b = skip_blanks(b, be);
    bool na = a < ae && *a == '-', nb = b < be && *b == '-';
    if (na)
        a++;
    if (nb)
        b++;
    // 数字の部分
    const char *ia = a, *ib = b;
    while (ia < ae && isdigit((unsigned char)*ia))
        ia++;
    while (ib < be && isdigit((unsigned char)*ib))
        ib++;
    const char *fa = ia < ae && *ia == '.' ? ia + 1 : ia, *fb = ib < be && *ib == '.' ? ib + 1 : ib;
    const char *fae = fa, *fbe = fb;
    while (fae < ae && isdigit((unsigned char)*fae))
        fae++;
    while (fbe < be && isdigit((unsigned char)*fbe))
        fbe++;
    // 先頭の 0 を飛ばす
    while (a < ia && *a == '0')
        a++;
    while (b < ib && *b == '0')
        b++;
    bool za = a == ia, zb = b == ib;
    for (const char *p = fa; p < fae && za; p++)
        za = *p == '0';
    for (const char *p = fb; p < fbe && zb; p++)
        zb = *p == '0';
    if (za)
        na = false;     // -0 は 0
    if (zb)
        nb = false;
    if (na != nb)
        return na ? -1 : 1;
    int sign = na ? -1 : 1;
    long la = ia - a, lb = ib - b;
    if (la != lb)
        return (la < lb ? -1 : 1) * sign;
    int c = memcmp(a, b, (size_t)la);
    if (c)
        return (c < 0 ? -1 : 1) * sign;
    while (fa < fae || fb < fbe) {
        int da = fa < fae ? *fa++ : '0', db = fb < fbe ? *fb++ : '0';
        if (da != db)
            return (da < db ? -1 : 1) * sign;
    }
    return 0;
}

static long double general(const char *a, const char *ae, int *kind)
{
    char buf[128];
    size_t n = (size_t)(ae - a) < sizeof buf - 1 ? (size_t)(ae - a) : sizeof buf - 1;
    memcpy(buf, a, n);
    buf[n] = '\0';
    char *end;
    long double v = strtold(buf, &end);
    *kind = end == buf ? 0 : isnan(v) ? 1 : 2;     // 数でない < NaN < 数（GNU と同じ）
    return v;
}

static int human_cmp(const char *a, const char *ae, const char *b, const char *be)
{
    static const char units[] = "KMGTPEZYRQ";
    const char *pa = skip_blanks(a, ae), *pb = skip_blanks(b, be);
    int ua = 0, ub = 0;
    const char *q;
    for (q = pa; q < ae && (isdigit((unsigned char)*q) || *q == '.' || *q == '-'); q++)
        ;
    if (q < ae && *q && strchr(units, toupper((unsigned char)*q)))
        ua = (int)(strchr(units, toupper((unsigned char)*q)) - units) + 1;
    for (q = pb; q < be && (isdigit((unsigned char)*q) || *q == '.' || *q == '-'); q++)
        ;
    if (q < be && *q && strchr(units, toupper((unsigned char)*q)))
        ub = (int)(strchr(units, toupper((unsigned char)*q)) - units) + 1;
    bool na = pa < ae && *pa == '-', nb = pb < be && *pb == '-';
    if (na != nb)
        return na ? -1 : 1;
    if (ua != ub)
        return (ua < ub ? -1 : 1) * (na ? -1 : 1);
    return num_cmp(a, ae, b, be);
}

static int month(const char *a, const char *ae)
{
    static const char *const m[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    a = skip_blanks(a, ae);
    if (ae - a < 3)
        return 0;
    for (int k = 0; k < 12; k++)
        if (toupper((unsigned char)a[0]) == m[k][0] && toupper((unsigned char)a[1]) == m[k][1] &&
            toupper((unsigned char)a[2]) == m[k][2])
            return k + 1;
    return 0;
}

static bool keep(const Key *k, unsigned char c)
{
    if (k->d && !(isblank(c) || isalnum(c)))
        return false;
    if (k->i && !isprint(c))
        return false;
    return true;
}

static int text_cmp(const Key *k, const char *a, const char *ae, const char *b, const char *be)
{
    if (!k->d && !k->i && !k->f) {
        size_t la = (size_t)(ae - a), lb = (size_t)(be - b);
        int c = memcmp(a, b, la < lb ? la : lb);
        return c ? c : la < lb ? -1 : la > lb;
    }
    for (;;) {
        while (a < ae && !keep(k, (unsigned char)*a))
            a++;
        while (b < be && !keep(k, (unsigned char)*b))
            b++;
        if (a >= ae || b >= be)
            return (a < ae) - (b < be);
        int x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (k->f) {
            x = toupper(x);
            y = toupper(y);
        }
        if (x != y)
            return x < y ? -1 : 1;
    }
}

static int key_cmp(const Key *k, const Line *x, const Line *y)
{
    const char *a, *ae, *b, *be;
    key_range(k, x, &a, &ae);
    key_range(k, y, &b, &be);
    int c;
    if (k->n) {
        c = num_cmp(a, ae, b, be);
    } else if (k->h) {
        c = human_cmp(a, ae, b, be);
    } else if (k->g) {
        int ka, kb;
        long double va = general(a, ae, &ka), vb = general(b, be, &kb);
        c = ka != kb ? (ka < kb ? -1 : 1) : ka < 2 ? 0 : va < vb ? -1 : va > vb;
    } else if (k->M) {
        int ma = month(a, ae), mb = month(b, be);
        c = ma < mb ? -1 : ma > mb;
    } else if (k->V) {
        char *sa = strndup(a, (size_t)(ae - a)), *sb = strndup(b, (size_t)(be - b));
        c = strverscmp(sa, sb);
        free(sa);
        free(sb);
    } else {
        c = text_cmp(k, a, ae, b, be);
    }
    return k->r ? -c : c;
}

static int line_cmp(const Line *x, const Line *y)
{
    for (int i = 0; i < nkeys; i++) {
        int c = key_cmp(&keys[i], x, y);
        if (c)
            return c;
    }
    if (stable || unique)
        return 0;
    size_t l = x->len < y->len ? x->len : y->len;
    int c = memcmp(x->s, y->s, l);
    c = c ? c : x->len < y->len ? -1 : x->len > y->len;
    return global.r ? -c : c;
}

// 安定な並べ替え（マージ）
static void merge_sort(Line *a, Line *tmp, size_t n)
{
    if (n < 2)
        return;
    size_t m = n / 2;
    merge_sort(a, tmp, m);
    merge_sort(a + m, tmp, n - m);
    if (line_cmp(&a[m - 1], &a[m]) <= 0)
        return;
    size_t i = 0, j = m, k = 0;
    while (i < m && j < n)
        tmp[k++] = line_cmp(&a[j], &a[i]) < 0 ? a[j++] : a[i++];
    while (i < m)
        tmp[k++] = a[i++];
    while (j < n)
        tmp[k++] = a[j++];
    memcpy(a, tmp, n * sizeof(Line));
}

static Line *lines;
static size_t nlines, caplines;

static void read_file(FILE *f)
{
    char *buf = nullptr;
    size_t cap = 0;
    ssize_t r;
    while ((r = getdelim(&buf, &cap, eol, f)) >= 0) {
        size_t len = (size_t)r;
        if (len && buf[len - 1] == eol)
            len--;
        if (nlines == caplines) {
            caplines = caplines ? caplines * 2 : 1024;
            lines = realloc(lines, caplines * sizeof(Line));
        }
        lines[nlines].s = malloc(len + 1);
        memcpy(lines[nlines].s, buf, len);
        lines[nlines].s[len] = '\0';
        lines[nlines].len = len;
        nlines++;
    }
    free(buf);
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"key", required_argument, nullptr, 'k'},
                                          {"field-separator", required_argument, nullptr, 't'},
                                          {"output", required_argument, nullptr, 'o'},
                                          {"unique", no_argument, nullptr, 'u'},
                                          {"stable", no_argument, nullptr, 's'},
                                          {"reverse", no_argument, nullptr, 'r'},
                                          {"numeric-sort", no_argument, nullptr, 'n'},
                                          {"human-numeric-sort", no_argument, nullptr, 'h'},
                                          {"general-numeric-sort", no_argument, nullptr, 'g'},
                                          {"version-sort", no_argument, nullptr, 'V'},
                                          {"ignore-case", no_argument, nullptr, 'f'},
                                          {"zero-terminated", no_argument, nullptr, 'z'},
                                          {}};
    const char *outname = nullptr;
    int c;
    while ((c = getopt_long(argc, argv, "bcCdfghiMmnrsuVk:t:o:zS:T:", longs, nullptr)) != -1) {
        switch (c) {
        case 'k': parse_key(optarg); break;
        case 't':
            if (strlen(optarg) != 1 && strcmp(optarg, "\\0"))
                die("multi-character tab '%s'", optarg);
            tab = strcmp(optarg, "\\0") ? (unsigned char)optarg[0] : 0;
            break;
        case 'o': outname = optarg; break;
        case 's': stable = true; break;
        case 'u': unique = true; break;
        case 'c': check = true; break;
        case 'C': check = check_quiet = true; break;
        case 'z': eol = '\0'; break;
        case 'm': case 'S': case 'T': break;
        default:
            if (!key_flag(&global, (char)c)) {
                fprintf(stderr, "Try 'sort --help' for more information.\n");
                return 2;
            }
        }
    }
    // 印のない鍵は全体の印を受け継ぐ。-k がなければ行全体
    for (int i = 0; i < nkeys; i++)
        if (!has_flags(&keys[i])) {
            long sf = keys[i].sf, sc = keys[i].sc, ef = keys[i].ef, ec = keys[i].ec;
            keys[i] = global;
            keys[i].sf = sf, keys[i].sc = sc, keys[i].ef = ef, keys[i].ec = ec;
        }
    if (!nkeys) {
        keys[0] = global;
        keys[0].sf = 1;
        nkeys = 1;
    }
    if (optind >= argc)
        read_file(stdin);
    for (int i = optind; i < argc; i++) {
        FILE *f = strcmp(argv[i], "-") ? fopen(argv[i], "r") : stdin;
        if (!f) {
            fprintf(stderr, "sort: cannot read: %s: %s\n", argv[i], strerror(errno));
            return 2;
        }
        read_file(f);
        if (f != stdin)
            fclose(f);
    }
    if (check) {
        for (size_t i = 1; i < nlines; i++) {
            int r = line_cmp(&lines[i - 1], &lines[i]);
            if (r > 0 || (unique && r == 0)) {
                if (!check_quiet)
                    fprintf(stderr, "sort: %s:%zu: disorder: %s\n", optind < argc ? argv[optind] : "-", i + 1,
                            lines[i].s);
                return 1;
            }
        }
        return 0;
    }
    Line *tmp = malloc((nlines ? nlines : 1) * sizeof(Line));
    merge_sort(lines, tmp, nlines);
    FILE *out = stdout;
    if (outname && (out = fopen(outname, "w")) == nullptr) {
        fprintf(stderr, "sort: open failed: %s: %s\n", outname, strerror(errno));
        return 2;
    }
    for (size_t i = 0; i < nlines; i++) {
        if (unique && i > 0 && line_cmp(&lines[i - 1], &lines[i]) == 0)
            continue;
        fwrite(lines[i].s, 1, lines[i].len, out);
        fputc(eol, out);
    }
    if (out != stdout && !close_out(out, "sort", outname))
        return 2;
    return 0;
}
