// tr [-c] [-d] [-s] [-t] SET1 [SET2]: 文字を置き換える・消す・続きをまとめる（GNU と同じ。バイトで数える。2026-11-27）。
// SET: a-z の範囲、\n \t \\ \NNN、[:alpha:] などの種類、[=c=]、SET2 の [c*N]・[c*]
#define _GNU_SOURCE
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAXSET 4096

static void die(const char *msg)
{
    fprintf(stderr, "tr: %s\nTry 'tr --help' for more information.\n", msg);
    exit(1);
}

// \ の後の 1 文字（8 進は 3 桁まで）を読み、文字を返す。*p を進める
static int esc(const char **p)
{
    const char *s = *p;
    int c;
    if (*s >= '0' && *s <= '7') {
        c = 0;
        for (int k = 0; k < 3 && *s >= '0' && *s <= '7'; k++)
            c = c * 8 + (*s++ - '0');
        *p = s;
        return c & 0xFF;
    }
    switch (*s) {
    case 'a': c = '\a'; break;
    case 'b': c = '\b'; break;
    case 'f': c = '\f'; break;
    case 'n': c = '\n'; break;
    case 'r': c = '\r'; break;
    case 't': c = '\t'; break;
    case 'v': c = '\v'; break;
    case '\0': c = '\\'; *p = s; return c;
    default: c = (unsigned char)*s; break;
    }
    *p = s + 1;
    return c;
}

static int one(const char **p)
{
    if (**p == '\\') {
        (*p)++;
        return esc(p);
    }
    return (unsigned char)*(*p)++;
}

static bool in_class(const char *name, int c)
{
    if (!strcmp(name, "alpha")) return isalpha(c);
    if (!strcmp(name, "digit")) return isdigit(c);
    if (!strcmp(name, "alnum")) return isalnum(c);
    if (!strcmp(name, "upper")) return isupper(c);
    if (!strcmp(name, "lower")) return islower(c);
    if (!strcmp(name, "space")) return isspace(c);
    if (!strcmp(name, "blank")) return c == ' ' || c == '\t';
    if (!strcmp(name, "punct")) return ispunct(c);
    if (!strcmp(name, "print")) return isprint(c);
    if (!strcmp(name, "graph")) return isgraph(c);
    if (!strcmp(name, "cntrl")) return iscntrl(c);
    if (!strcmp(name, "xdigit")) return isxdigit(c);
    return false;
}

static const char *const class_names[] = {"alpha", "digit", "alnum", "upper", "lower", "space",
                                          "blank", "punct", "print", "graph", "cntrl", "xdigit"};

// SET を並びに開く。fill: [c*] のあった位置（なければ -1）と文字
static int expand(const char *s, int *out, bool set2, int *fill_at, int *fill_c)
{
    int n = 0;
    *fill_at = -1;
    while (*s) {
        if (n >= MAXSET - 256)
            die("set too long");
        if (s[0] == '[' && s[1] == ':') {
            const char *e = strstr(s + 2, ":]");
            if (e) {
                char name[16];
                size_t l = (size_t)(e - s - 2);
                snprintf(name, sizeof name, "%.*s", (int)(l < 15 ? l : 15), s + 2);
                bool known = false;
                for (size_t k = 0; k < sizeof class_names / sizeof class_names[0]; k++)
                    known |= !strcmp(name, class_names[k]);
                if (!known) {
                    fprintf(stderr, "tr: invalid character class '%s'\n", name);
                    exit(1);
                }
                for (int c = 0; c < 256; c++)
                    if (in_class(name, c))
                        out[n++] = c;
                s = e + 2;
                continue;
            }
        }
        if (s[0] == '[' && s[1] == '=' && s[2] && s[3] == '=' && s[4] == ']') {
            out[n++] = (unsigned char)s[2];
            s += 5;
            continue;
        }
        if (set2 && s[0] == '[' && s[1]) {
            // [c*N] か [c*]
            const char *q = s + 1;
            int c = one(&q);
            if (*q == '*') {
                const char *r = q + 1;
                char *end;
                long cnt = strtol(r, &end, *r == '0' ? 8 : 10);
                if (*end == ']') {
                    if (end == r || cnt == 0) {
                        *fill_at = n;
                        *fill_c = c;
                    } else {
                        for (long k = 0; k < cnt && n < MAXSET - 256; k++)
                            out[n++] = c;
                    }
                    s = end + 1;
                    continue;
                }
            }
        }
        int c = one(&s);
        if (*s == '-' && s[1]) {
            const char *t = s + 1;
            int hi = one(&t);
            if (hi < c) {
                fprintf(stderr, "tr: range-endpoints of '%c-%c' are in reverse collating sequence order\n", c, hi);
                exit(1);
            }
            for (int k = c; k <= hi; k++)
                out[n++] = k;
            s = t;
            continue;
        }
        out[n++] = c;
    }
    return n;
}

int main(int argc, char **argv)
{
    bool comp = false, del = false, squeeze = false, trunc = false;
    int c;
    while ((c = getopt(argc, argv, "+cCdst")) != -1) {
        switch (c) {
        case 'c': case 'C': comp = true; break;
        case 'd': del = true; break;
        case 's': squeeze = true; break;
        case 't': trunc = true; break;
        default: fprintf(stderr, "Try 'tr --help' for more information.\n"); return 1;
        }
    }
    int nargs = argc - optind;
    if (nargs < 1)
        die("missing operand");
    bool translate = !del && nargs >= 2;
    if (del && !squeeze && nargs > 1) {
        fprintf(stderr, "tr: extra operand '%s'\nOnly one string may be given when deleting without squeezing repeats.\nTry 'tr --help' for more information.\n", argv[optind + 1]);
        return 1;
    }
    if (!del && !squeeze && nargs < 2) {
        fprintf(stderr, "tr: missing operand after '%s'\nTwo strings must be given when translating.\nTry 'tr --help' for more information.\n", argv[optind]);
        return 1;
    }
    if (nargs > 2) {
        fprintf(stderr, "tr: extra operand '%s'\nTry 'tr --help' for more information.\n", argv[optind + 2]);
        return 1;
    }
    static int s1[MAXSET], s2[MAXSET];
    int fill_at, fill_c, f2_at, f2_c;
    int n1 = expand(argv[optind], s1, false, &fill_at, &fill_c);
    int n2 = nargs >= 2 ? expand(argv[optind + 1], s2, true, &f2_at, &f2_c) : 0;
    bool in1[256] = {0};
    for (int k = 0; k < n1; k++)
        in1[s1[k]] = true;
    if (comp) {
        // 補集合（0〜255 の順）
        n1 = 0;
        for (int k = 0; k < 256; k++) {
            bool was = in1[k];
            in1[k] = !was;
            if (!was)
                s1[n1++] = k;
        }
    }
    int map[256];
    for (int k = 0; k < 256; k++)
        map[k] = k;
    if (translate) {
        if (nargs >= 2 && f2_at >= 0) {
            // [c*] を SET1 の長さまで広げる
            int extra = n1 - (n2);
            if (extra > 0) {
                memmove(s2 + f2_at + extra, s2 + f2_at, sizeof(int) * (size_t)(n2 - f2_at));
                for (int k = 0; k < extra; k++)
                    s2[f2_at + k] = f2_c;
                n2 += extra;
            }
        }
        if (n2 == 0)
            die("when not truncating set1, string2 must be non-empty");
        if (trunc && n1 > n2)
            n1 = n2;
        for (int k = 0; k < n1; k++)
            map[s1[k]] = s2[k < n2 ? k : n2 - 1];
    }
    // まとめる対象: 置き換え・消してからまとめるなら SET2、まとめるだけなら SET1
    bool sq[256] = {0};
    if (squeeze) {
        if (nargs >= 2)
            for (int k = 0; k < n2; k++)
                sq[s2[k]] = true;
        else
            for (int k = 0; k < 256; k++)
                sq[k] = in1[k];
    }
    int last = -1;
    char buf[8192];
    ssize_t r;
    static char out[8192];
    while ((r = read(0, buf, sizeof buf)) > 0) {
        size_t o = 0;
        for (ssize_t k = 0; k < r; k++) {
            int ch = (unsigned char)buf[k];
            if (del && in1[ch])
                continue;
            if (translate)
                ch = map[ch];
            if (squeeze && sq[ch] && ch == last)
                continue;
            last = ch;
            out[o++] = (char)ch;
        }
        fwrite(out, 1, o, stdout);
    }
    return 0;
}
