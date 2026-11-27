// diff [-u|-U N] [-q] [-s] [-i] [-w] [-b] [-r] [-N] FILE1 FILE2: 2 つのファイル（フォルダ）の違い（GNU の diff と同じ
// 書き方と出力の形。2026-11-27）。行の比べは GNU と同じ方法（Myers の中央から探す compareseq と、変わった所を
// 寄せる shift_boundaries。GNU diff の analyze.c・diffseq.h の手順）。GNU の、相手にない行を先に除く速くする処理
// （discard_confusing_lines）はしないので、同じ数の違いの別の組み合わせを選ぶことがまれにある。
// 終了の値: 同じ 0、違う 1、誤り 2
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool unified, brief, report_same, icase, ignore_all_space, ignore_space_change, recursive, new_file;
static long context = 3;

typedef struct {
    const char *name;       // 見出しに出す名前
    char *data;
    size_t size;
    char **line;            // 行の始め
    size_t *len;            // 改行を除いた長さ
    long n;
    bool no_eol;            // 最後の行に改行がない
    long *eq;               // 同じ中身の行に同じ番号
    char *changed;          // changed[-1]・changed[n] も使う（0）
    struct stat st;
    bool missing;           // -N でない側
} File;

static int load(File *f, const char *path)
{
    FILE *fp = strcmp(path, "-") ? fopen(path, "rb") : stdin;
    if (!fp) {
        fprintf(stderr, "diff: %s: %s\n", path, strerror(errno));
        return -1;
    }
    if (fp != stdin)
        fstat(fileno(fp), &f->st);
    else
        f->st.st_mtime = time(nullptr);
    size_t cap = 0;
    f->data = nullptr;
    f->size = 0;
    char buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, fp)) > 0) {
        if (f->size + r + 1 > cap) {
            cap = (f->size + r + 1) * 2;
            f->data = realloc(f->data, cap);
        }
        memcpy(f->data + f->size, buf, r);
        f->size += r;
    }
    if (fp != stdin)
        fclose(fp);
    if (!f->data)
        f->data = calloc(1, 1);
    long cap_l = 64;
    f->line = malloc((size_t)cap_l * sizeof(char *));
    f->len = malloc((size_t)cap_l * sizeof(size_t));
    f->n = 0;
    size_t s = 0;
    while (s < f->size) {
        char *nl = memchr(f->data + s, '\n', f->size - s);
        size_t e = nl ? (size_t)(nl - f->data) : f->size;
        if (f->n == cap_l) {
            cap_l *= 2;
            f->line = realloc(f->line, (size_t)cap_l * sizeof(char *));
            f->len = realloc(f->len, (size_t)cap_l * sizeof(size_t));
        }
        f->line[f->n] = f->data + s;
        f->len[f->n] = e - s;
        f->n++;
        if (!nl)
            f->no_eol = true;
        s = e + 1;
    }
    return 0;
}

static bool is_binary(const File *f)
{
    size_t n = f->size < 4096 ? f->size : 4096;
    return memchr(f->data, 0, n) != nullptr;
}

// 比べるための形（-i・-w・-b）に直した行
static char *norm(const char *s, size_t n, size_t *out_len)
{
    char *o = malloc(n + 1);
    size_t k = 0;
    bool space = false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((ignore_all_space || ignore_space_change) && isspace(c)) {
            space = true;
            continue;
        }
        if (space && ignore_space_change && k > 0)
            o[k++] = ' ';
        space = false;
        o[k++] = (char)(icase ? tolower(c) : c);
    }
    *out_len = k;
    return o;
}

// 行に番号を付ける（同じ中身なら同じ番号）。簡単なハッシュ表
typedef struct {
    char *s;
    size_t n;
    long id;
} Ent;
static Ent *tab;
static size_t tabcap;
static long nextid;

static unsigned long hash(const char *s, size_t n)
{
    unsigned long h = 1469598103934665603UL;
    for (size_t i = 0; i < n; i++)
        h = (h ^ (unsigned char)s[i]) * 1099511628211UL;
    return h;
}

static long id_of(const char *s, size_t n)
{
    size_t nl;
    char *k = norm(s, n, &nl);
    unsigned long h = hash(k, nl);
    for (size_t i = h & (tabcap - 1);; i = (i + 1) & (tabcap - 1)) {
        if (!tab[i].s) {
            tab[i] = (Ent){k, nl, nextid++};
            return tab[i].id;
        }
        if (tab[i].n == nl && !memcmp(tab[i].s, k, nl)) {
            free(k);
            return tab[i].id;
        }
    }
}

static long *xv, *yv;           // 番号の並び
static char *xchg, *ychg;
static long *fd, *bd;           // 対角線ごと（-ylim から xlim まで）
static long doff;

static void diag(long xoff, long xlim, long yoff, long ylim, long *xmid, long *ymid)
{
    const long dmin = xoff - ylim, dmax = xlim - yoff, fmid = xoff - yoff, bmid = xlim - ylim;
    long fmin = fmid, fmax = fmid, bmin = bmid, bmax = bmid;
    bool odd = (fmid - bmid) & 1;
    long *F = fd + doff, *B = bd + doff;
    F[fmid] = xoff;
    B[bmid] = xlim;
    for (;;) {
        if (fmin > dmin)
            F[--fmin - 1] = -1;
        else
            ++fmin;
        if (fmax < dmax)
            F[++fmax + 1] = -1;
        else
            --fmax;
        for (long d = fmax; d >= fmin; d -= 2) {
            long tlo = F[d - 1], thi = F[d + 1];
            long x0 = tlo < thi ? thi : tlo + 1, x, y;
            for (x = x0, y = x0 - d; x < xlim && y < ylim && xv[x] == yv[y]; x++, y++)
                ;
            F[d] = x;
            if (odd && bmin <= d && d <= bmax && B[d] <= x) {
                *xmid = x;
                *ymid = y;
                return;
            }
        }
        if (bmin > dmin)
            B[--bmin - 1] = LONG_MAX;
        else
            ++bmin;
        if (bmax < dmax)
            B[++bmax + 1] = LONG_MAX;
        else
            --bmax;
        for (long d = bmax; d >= bmin; d -= 2) {
            long tlo = B[d - 1], thi = B[d + 1];
            long x0 = tlo < thi ? tlo : thi - 1, x, y;
            for (x = x0, y = x0 - d; xoff < x && yoff < y && xv[x - 1] == yv[y - 1]; x--, y--)
                ;
            B[d] = x;
            if (!odd && fmin <= d && d <= fmax && x <= F[d]) {
                *xmid = x;
                *ymid = y;
                return;
            }
        }
    }
}

static void compareseq(long xoff, long xlim, long yoff, long ylim)
{
    while (xoff < xlim && yoff < ylim && xv[xoff] == yv[yoff])
        xoff++, yoff++;
    while (xoff < xlim && yoff < ylim && xv[xlim - 1] == yv[ylim - 1])
        xlim--, ylim--;
    if (xoff == xlim) {
        while (yoff < ylim)
            ychg[yoff++] = 1;
    } else if (yoff == ylim) {
        while (xoff < xlim)
            xchg[xoff++] = 1;
    } else {
        long xm, ym;
        diag(xoff, xlim, yoff, ylim, &xm, &ym);
        compareseq(xoff, xm, yoff, ym);
        compareseq(xm, xlim, ym, ylim);
    }
}

static void shift_boundaries(char *changed, const char *other_changed, const long *equivs, long i_end)
{
    long i = 0, j = 0;
    for (;;) {
        long runlength, start, corresponding;
        while (i < i_end && !changed[i]) {
            while (other_changed[j++])
                ;
            i++;
        }
        if (i == i_end)
            break;
        start = i;
        while (changed[++i])
            ;
        while (other_changed[j])
            j++;
        do {
            runlength = i - start;
            while (start && equivs[start - 1] == equivs[i - 1]) {
                changed[--start] = 1;
                changed[--i] = 0;
                while (changed[start - 1])
                    start--;
                while (other_changed[--j])
                    ;
            }
            corresponding = other_changed[j - 1] ? i : i_end;
            while (i != i_end && equivs[start] == equivs[i]) {
                changed[start++] = 0;
                changed[i++] = 1;
                while (changed[i])
                    i++;
                while (other_changed[++j])
                    corresponding = i;
            }
        } while (runlength != i - start);
        while (corresponding < i) {
            changed[--start] = 1;
            changed[--i] = 0;
            while (other_changed[--j])
                ;
        }
    }
}

// 違いの塊: a の [a0, a1)、b の [b0, b1)
typedef struct {
    long a0, a1, b0, b1;
} Hunk;

static void put_line(char mark, const File *f, long i)
{
    if (mark)
        printf("%c%s", mark, unified ? "" : " ");
    fwrite(f->line[i], 1, f->len[i], stdout);
    putchar('\n');
    if (i == f->n - 1 && f->no_eol)
        printf("\\ No newline at end of file\n");
}

static void range(long lo, long hi)    // 1 から、hi は含む（通常の形）
{
    if (lo >= hi)
        printf("%ld", hi);
    else
        printf("%ld,%ld", lo, hi);
}

static void print_normal(const File *a, const File *b, const Hunk *h, int nh)
{
    for (int k = 0; k < nh; k++) {
        long a0 = h[k].a0, a1 = h[k].a1, b0 = h[k].b0, b1 = h[k].b1;
        char op = a0 == a1 ? 'a' : b0 == b1 ? 'd' : 'c';
        if (op == 'a')
            printf("%ld", a0);
        else
            range(a0 + 1, a1);
        putchar(op);
        if (op == 'd')
            printf("%ld", b0);
        else
            range(b0 + 1, b1);
        putchar('\n');
        for (long i = a0; i < a1; i++)
            put_line('<', a, i);
        if (op == 'c')
            printf("---\n");
        for (long i = b0; i < b1; i++)
            put_line('>', b, i);
    }
}

static void stamp(const File *f)
{
    if (f->missing) {
        printf("1970-01-01 00:00:00.000000000 +0000");
        return;
    }
    struct tm tm;
    localtime_r(&f->st.st_mtime, &tm);
    char buf[64];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S.000000000 %z", &tm);
    fputs(buf, stdout);
}

static void uni_range(long start, long count)
{
    if (count == 1)
        printf("%ld", start + 1);
    else
        printf("%ld,%ld", count ? start + 1 : start, count);
}

static void print_unified(const File *a, const File *b, const Hunk *h, int nh)
{
    printf("--- %s\t", a->name);
    stamp(a);
    printf("\n+++ %s\t", b->name);
    stamp(b);
    putchar('\n');
    for (int k = 0; k < nh;) {
        // 間が 2 × context 以下の塊はまとめる
        int e = k;
        while (e + 1 < nh && h[e + 1].a0 - h[e].a1 <= 2 * context)
            e++;
        long a0 = h[k].a0 - context, b0 = h[k].b0 - context;
        if (a0 < 0)
            a0 = 0;
        if (b0 < 0)
            b0 = 0;
        long a1 = h[e].a1 + context, b1 = h[e].b1 + context;
        if (a1 > a->n)
            a1 = a->n;
        if (b1 > b->n)
            b1 = b->n;
        // 前の文脈は両方で同じ数
        long pre = h[k].a0 - a0 < h[k].b0 - b0 ? h[k].a0 - a0 : h[k].b0 - b0;
        a0 = h[k].a0 - pre;
        b0 = h[k].b0 - pre;
        long post = a1 - h[e].a1 < b1 - h[e].b1 ? a1 - h[e].a1 : b1 - h[e].b1;
        a1 = h[e].a1 + post;
        b1 = h[e].b1 + post;
        printf("@@ -");
        uni_range(a0, a1 - a0);
        printf(" +");
        uni_range(b0, b1 - b0);
        printf(" @@\n");
        long i = a0, j = b0;
        for (int m = k; m <= e; m++) {
            while (i < h[m].a0)
                put_line(' ', a, i++), j++;
            for (; i < h[m].a1; i++)
                put_line('-', a, i);
            for (; j < h[m].b1; j++)
                put_line('+', b, j);
        }
        while (i < a1)
            put_line(' ', a, i++), j++;
        k = e + 1;
    }
}

static void free_file(File *f)
{
    free(f->data);
    free(f->line);
    free(f->len);
}

// 2 つのファイルを比べる。0 同じ、1 違う、2 誤り
static int diff_files(const char *p1, const char *p2, const char *label)
{
    File a = {.name = p1}, b = {.name = p2};
    if (new_file && strcmp(p1, "-") && access(p1, F_OK) != 0)
        a.missing = true;
    if (new_file && strcmp(p2, "-") && access(p2, F_OK) != 0)
        b.missing = true;
    if ((!a.missing && load(&a, p1) < 0) || (!b.missing && load(&b, p2) < 0))
        return 2;
    if (a.missing)
        a.data = calloc(1, 1), a.line = malloc(sizeof(char *)), a.len = malloc(sizeof(size_t));
    if (b.missing)
        b.data = calloc(1, 1), b.line = malloc(sizeof(char *)), b.len = malloc(sizeof(size_t));
    if (is_binary(&a) || is_binary(&b)) {
        bool same = a.size == b.size && !memcmp(a.data, b.data, a.size);
        if (!same) {
            if (label)
                printf("%s\n", label);
            printf("Binary files %s and %s differ\n", p1, p2);
        }
        free_file(&a);
        free_file(&b);
        return same ? 0 : 1;
    }
    tabcap = 64;
    while (tabcap < (size_t)(a.n + b.n) * 2 + 16)
        tabcap *= 2;
    tab = calloc(tabcap, sizeof(Ent));
    nextid = 0;
    xv = malloc((size_t)(a.n + 1) * sizeof(long));
    yv = malloc((size_t)(b.n + 1) * sizeof(long));
    for (long i = 0; i < a.n; i++)
        xv[i] = id_of(a.line[i], a.len[i]);
    for (long i = 0; i < b.n; i++)
        yv[i] = id_of(b.line[i], b.len[i]);
    // 最後の行の改行の有無も違いに数える（GNU と同じ）
    if (a.n && b.n && a.no_eol != b.no_eol) {
        if (a.no_eol)
            xv[a.n - 1] = -2;
        else
            yv[b.n - 1] = -3;
    }
    char *xc = calloc((size_t)a.n + 2, 1), *yc = calloc((size_t)b.n + 2, 1);
    xchg = xc + 1;
    ychg = yc + 1;
    long diags = a.n + b.n + 3;
    fd = malloc((size_t)(diags + 2) * sizeof(long));
    bd = malloc((size_t)(diags + 2) * sizeof(long));
    doff = b.n + 1;
    compareseq(0, a.n, 0, b.n);
    shift_boundaries(xchg, ychg, xv, a.n);
    shift_boundaries(ychg, xchg, yv, b.n);
    // 塊に
    Hunk *h = nullptr;
    int nh = 0, caph = 0;
    long i = 0, j = 0;
    while (i < a.n || j < b.n) {
        if ((i < a.n && xchg[i]) || (j < b.n && ychg[j])) {
            long a0 = i, b0 = j;
            while (i < a.n && xchg[i])
                i++;
            while (j < b.n && ychg[j])
                j++;
            if (nh == caph) {
                caph = caph ? caph * 2 : 16;
                h = realloc(h, (size_t)caph * sizeof(Hunk));
            }
            h[nh++] = (Hunk){a0, i, b0, j};
        } else {
            i++;
            j++;
        }
    }
    int r = nh ? 1 : 0;
    if (nh) {
        if (brief) {
            printf("Files %s and %s differ\n", p1, p2);
        } else {
            if (label)
                printf("%s\n", label);
            if (unified)
                print_unified(&a, &b, h, nh);
            else
                print_normal(&a, &b, h, nh);
        }
    } else if (report_same) {
        printf("Files %s and %s are identical\n", p1, p2);
    }
    for (size_t k = 0; k < tabcap; k++)
        free(tab[k].s);
    free(tab);
    free(xv);
    free(yv);
    free(xc);
    free(yc);
    free(fd);
    free(bd);
    free(h);
    free_file(&a);
    free_file(&b);
    return r;
}

static int cmp_names(const void *x, const void *y)
{
    return strcmp(*(char *const *)x, *(char *const *)y);
}

static char **list_dir(const char *path, int *n)
{
    DIR *d = opendir(path);
    char **v = nullptr;
    int cap = 0;
    *n = 0;
    if (!d)
        return nullptr;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (*n == cap) {
            cap = cap ? cap * 2 : 32;
            v = realloc(v, (size_t)cap * sizeof(char *));
        }
        v[(*n)++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(v, (size_t)*n, sizeof(char *), cmp_names);
    return v;
}

static const char *argv_line;   // フォルダの中のファイルの見出し（"diff -r ..."）

static int diff_dirs(const char *d1, const char *d2)
{
    int n1, n2, r = 0;
    char **a = list_dir(d1, &n1), **b = list_dir(d2, &n2);
    int i = 0, j = 0;
    while (i < n1 || j < n2) {
        int c = i >= n1 ? 1 : j >= n2 ? -1 : strcmp(a[i], b[j]);
        char p1[PATH_MAX], p2[PATH_MAX];
        if (c < 0 && !new_file) {
            printf("Only in %s: %s\n", d1, a[i++]);
            r |= 1;
            continue;
        }
        if (c > 0 && !new_file) {
            printf("Only in %s: %s\n", d2, b[j++]);
            r |= 1;
            continue;
        }
        const char *name = c <= 0 ? a[i] : b[j];
        snprintf(p1, sizeof p1, "%s/%s", d1, name);
        snprintf(p2, sizeof p2, "%s/%s", d2, name);
        struct stat s1 = {0}, s2 = {0};
        bool e1 = stat(p1, &s1) == 0, e2 = stat(p2, &s2) == 0;
        if ((e1 && S_ISDIR(s1.st_mode)) || (e2 && S_ISDIR(s2.st_mode))) {
            if (e1 && e2 && S_ISDIR(s1.st_mode) && S_ISDIR(s2.st_mode)) {
                r |= recursive ? diff_dirs(p1, p2) : (printf("Common subdirectories: %s and %s\n", p1, p2), 0);
            } else if (e1 && e2) {
                printf("File %s is a %s while file %s is a %s\n", p1, S_ISDIR(s1.st_mode) ? "directory" : "regular file",
                       p2, S_ISDIR(s2.st_mode) ? "directory" : "regular file");
                r |= 1;
            }
        } else {
            char label[PATH_MAX * 3];
            snprintf(label, sizeof label, "%s %s %s", argv_line, p1, p2);
            r |= diff_files(p1, p2, label);
        }
        if (c <= 0)
            i++;
        if (c >= 0)
            j++;
    }
    for (int k = 0; k < n1; k++)
        free(a[k]);
    for (int k = 0; k < n2; k++)
        free(b[k]);
    free(a);
    free(b);
    return r;
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"unified", optional_argument, nullptr, 'u'},
                                          {"brief", no_argument, nullptr, 'q'},
                                          {"report-identical-files", no_argument, nullptr, 's'},
                                          {"ignore-case", no_argument, nullptr, 'i'},
                                          {"ignore-all-space", no_argument, nullptr, 'w'},
                                          {"ignore-space-change", no_argument, nullptr, 'b'},
                                          {"recursive", no_argument, nullptr, 'r'},
                                          {"new-file", no_argument, nullptr, 'N'},
                                          {}};
    int c;
    while ((c = getopt_long(argc, argv, "uU:qsiwbrNa", longs, nullptr)) != -1) {
        switch (c) {
        case 'u': unified = true; if (optarg) context = atol(optarg); break;
        case 'U': unified = true; context = atol(optarg); break;
        case 'q': brief = true; break;
        case 's': report_same = true; break;
        case 'i': icase = true; break;
        case 'w': ignore_all_space = true; break;
        case 'b': ignore_space_change = true; break;
        case 'r': recursive = true; break;
        case 'N': new_file = true; break;
        case 'a': break;
        default: fprintf(stderr, "diff: Try 'diff --help' for more information.\n"); return 2;
        }
    }
    if (argc - optind != 2) {
        fprintf(stderr, argc - optind < 2 ? "diff: missing operand after '%s'\ndiff: Try 'diff --help' for more information.\n"
                                          : "diff: extra operand '%s'\ndiff: Try 'diff --help' for more information.\n",
                argc - optind < 2 ? argv[argc - 1] : argv[optind + 2]);
        return 2;
    }
    // 見出しの "diff -r ..." の形（GNU は動かしたときのオプションを並べる）
    static char line[1024];
    size_t o = (size_t)snprintf(line, sizeof line, "diff");
    for (int k = 1; k < optind && o < sizeof line; k++)
        o += (size_t)snprintf(line + o, sizeof line - o, " %s", argv[k]);
    argv_line = line;
    const char *p1 = argv[optind], *p2 = argv[optind + 1];
    struct stat s1, s2;
    bool d1 = strcmp(p1, "-") && stat(p1, &s1) == 0 && S_ISDIR(s1.st_mode);
    bool d2 = strcmp(p2, "-") && stat(p2, &s2) == 0 && S_ISDIR(s2.st_mode);
    if (d1 && d2)
        return diff_dirs(p1, p2);
    char buf1[PATH_MAX], buf2[PATH_MAX];
    if (d1) {   // フォルダとファイル: フォルダの中の同じ名前
        const char *base = strrchr(p2, '/');
        snprintf(buf1, sizeof buf1, "%s/%s", p1, base ? base + 1 : p2);
        p1 = buf1;
    } else if (d2) {
        const char *base = strrchr(p1, '/');
        snprintf(buf2, sizeof buf2, "%s/%s", p2, base ? base + 1 : p1);
        p2 = buf2;
    }
    return diff_files(p1, p2, nullptr);
}
