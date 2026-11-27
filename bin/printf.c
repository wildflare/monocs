// printf FORMAT [ARGUMENT]...: 書式付きで出す（GNU の printf と同じ。2026-11-27）。
// 引数が残っている間は FORMAT を繰り返す。%d %i %o %u %x %X %c %s %b %q %e %E %f %F %g %G %a %A %%、
// 幅・精度（* も）・フラグ（- + 空白 # 0）。FORMAT の \n \t \\ \NNN \xHH \uHHHH など。%b は引数の \ も解き、\c で終わる。
// 数の引数は 0x・0 で始まる 16 進・8 進、'c（文字の番号）も（GNU と同じ）
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int status;
static bool stop;           // \c

static void put_utf8(unsigned long cp)
{
    if (cp < 0x80) {
        putchar((int)cp);
    } else if (cp < 0x800) {
        putchar((int)(0xC0 | cp >> 6));
        putchar((int)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        putchar((int)(0xE0 | cp >> 12));
        putchar((int)(0x80 | (cp >> 6 & 0x3F)));
        putchar((int)(0x80 | (cp & 0x3F)));
    } else {
        putchar((int)(0xF0 | cp >> 18));
        putchar((int)(0x80 | (cp >> 12 & 0x3F)));
        putchar((int)(0x80 | (cp >> 6 & 0x3F)));
        putchar((int)(0x80 | (cp & 0x3F)));
    }
}

static int hexval(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// \ の後を 1 つ解いて出す。読んだ文字の数を返す。in_b: %b の引数（8 進は \0NNN、\c で終わる）
static int escape(const char *p, bool in_b)
{
    int n = 1;
    switch (*p) {
    case 'a': putchar('\a'); break;
    case 'b': putchar('\b'); break;
    case 'e': putchar(0x1b); break;
    case 'f': putchar('\f'); break;
    case 'n': putchar('\n'); break;
    case 'r': putchar('\r'); break;
    case 't': putchar('\t'); break;
    case 'v': putchar('\v'); break;
    case '\\': putchar('\\'); break;
    case '"': putchar('"'); break;
    case 'c':
        if (in_b) {
            stop = true;
            break;
        }
        putchar('\\');
        putchar('c');
        break;
    case 'x': {
        int v = 0, k = 0;
        while (k < 2 && hexval(p[1 + k]) >= 0)
            v = v * 16 + hexval(p[1 + k++]);
        if (!k) {
            fprintf(stderr, "printf: missing hexadecimal number in escape\n");
            exit(1);
        }
        putchar(v);
        n += k;
        break;
    }
    case 'u':
    case 'U': {
        int want = *p == 'u' ? 4 : 8, k = 0;
        unsigned long v = 0;
        while (k < want && hexval(p[1 + k]) >= 0)
            v = v * 16 + (unsigned long)hexval(p[1 + k++]);
        if (k != want) {
            fprintf(stderr, "printf: missing hexadecimal number in escape\n");
            exit(1);
        }
        put_utf8(v);
        n += k;
        break;
    }
    default:
        if (*p >= '0' && *p <= '7') {
            int v = 0, k = 0;
            const char *q = p;
            if (in_b && *q == '0')
                q++;        // %b の \0NNN
            while (k < 3 && q[k] >= '0' && q[k] <= '7')
                v = v * 8 + (q[k++] - '0');
            putchar(v & 0xFF);
            n = (int)(q - p) + k;
            break;
        }
        putchar('\\');
        if (*p)
            putchar(*p);
        else
            n = 0;
        break;
    }
    return n;
}

static void print_b(const char *s)
{
    for (; *s && !stop; s++) {
        if (*s == '\\')
            s += escape(s + 1, true);
        else
            putchar(*s);
    }
}

// シェルに読み直せる形（%q。bash と同じく、特別な文字がなければそのまま、あれば ' で囲む）
static void print_q(const char *s)
{
    if (!*s) {
        fputs("''", stdout);
        return;
    }
    bool plain = true;
    for (const char *p = s; *p; p++)
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-./=+,:@%^", *p) &&
            !((unsigned char)*p >= 0x80))
            plain = false;
    if (plain) {
        fputs(s, stdout);
        return;
    }
    // ' を含み、"..." の中で特別な文字（$ ` \ " !）がなければ "..."（GNU と同じ）
    if (strchr(s, '\'') && !strpbrk(s, "$`\\\"!")) {
        printf("\"%s\"", s);
        return;
    }
    putchar('\'');
    for (const char *p = s; *p; p++) {
        if (*p == '\'')
            fputs("'\\''", stdout);
        else
            putchar(*p);
    }
    putchar('\'');
}

static void bad_num(const char *s)
{
    fprintf(stderr, "printf: '%s': expected a numeric value\n", s);
    status = 1;
}

static intmax_t arg_int(const char *s)
{
    if ((s[0] == '\'' || s[0] == '"') && s[1]) {
        // 'c: 文字の番号（UTF-8 は 1 文字の番号）
        const unsigned char *u = (const unsigned char *)s + 1;
        if (u[0] < 0x80)
            return u[0];
        int l = u[0] >= 0xF0 ? 4 : u[0] >= 0xE0 ? 3 : 2;
        intmax_t v = u[0] & (0x3F >> (l - 1));
        for (int k = 1; k < l && u[k]; k++)
            v = v << 6 | (u[k] & 0x3F);
        return v;
    }
    if (!*s)
        return 0;
    char *end;
    errno = 0;
    intmax_t v = strtoimax(s, &end, 0);
    if (errno == ERANGE) {
        fprintf(stderr, "printf: '%s': Numerical result out of range\n", s);
        status = 1;
    } else if (*end) {
        if (end == s)
            bad_num(s);
        else {
            fprintf(stderr, "printf: '%s': value not completely converted\n", s);
            status = 1;
        }
    }
    return v;
}

static uintmax_t arg_uint(const char *s)
{
    if (*s == '-')
        return (uintmax_t)arg_int(s);
    if ((s[0] == '\'' || s[0] == '"') && s[1])
        return (uintmax_t)arg_int(s);
    if (!*s)
        return 0;
    char *end;
    errno = 0;
    uintmax_t v = strtoumax(s, &end, 0);
    if (*end) {
        if (end == s)
            bad_num(s);
        else {
            fprintf(stderr, "printf: '%s': value not completely converted\n", s);
            status = 1;
        }
    }
    return v;
}

static long double arg_float(const char *s)
{
    if ((s[0] == '\'' || s[0] == '"') && s[1])
        return (long double)arg_int(s);
    if (!*s)
        return 0;
    char *end;
    long double v = strtold(s, &end);
    if (*end) {
        if (end == s)
            bad_num(s);
        else {
            fprintf(stderr, "printf: '%s': value not completely converted\n", s);
            status = 1;
        }
    }
    return v;
}

// FORMAT を 1 回出す。使った引数の数を返す
static int run(const char *fmt, int argc, char **argv)
{
    int used = 0;
#define NEXT() (used < argc ? argv[used++] : (used++, ""))
    for (const char *p = fmt; *p && !stop; p++) {
        if (*p == '\\') {
            p += escape(p + 1, false);
            continue;
        }
        if (*p != '%') {
            putchar(*p);
            continue;
        }
        if (p[1] == '%') {
            putchar('%');
            p++;
            continue;
        }
        // %[flags][width][.prec]conv
        char spec[64];
        int k = 0;
        spec[k++] = '%';
        p++;
        while (*p && strchr("-+ #0'", *p) && k < 40)
            spec[k++] = *p++;
        int width = 0, prec = -1;
        bool have_w = false, have_p = false;
        if (*p == '*') {
            width = (int)arg_int(NEXT());
            have_w = true;
            p++;
        } else {
            while (*p >= '0' && *p <= '9' && k < 50)
                spec[k++] = *p++;
        }
        if (*p == '.') {
            p++;
            have_p = true;
            if (*p == '*') {
                prec = (int)arg_int(NEXT());
                p++;
            } else {
                prec = 0;
                while (*p >= '0' && *p <= '9')
                    prec = prec * 10 + (*p++ - '0');
            }
        }
        while (*p && strchr("hlLjzt", *p))    // 大きさの指定は読み捨てる（GNU と同じ）
            p++;
        char conv = *p;
        if (!conv) {
            fprintf(stderr, "printf: %%: invalid conversion specification\n");
            exit(1);
        }
        if (have_w)
            k += snprintf(spec + k, sizeof spec - (size_t)k, "*");
        if (have_p)
            k += snprintf(spec + k, sizeof spec - (size_t)k, ".*");
        spec[k] = '\0';
        char full[80];
        const char *arg;
#define OUT(suffix, ...)                                                                        \
    do {                                                                                        \
        snprintf(full, sizeof full, "%s" suffix, spec);                                         \
        if (have_w && have_p)                                                                   \
            printf(full, width, prec, __VA_ARGS__);                                             \
        else if (have_w)                                                                        \
            printf(full, width, __VA_ARGS__);                                                   \
        else if (have_p)                                                                        \
            printf(full, prec, __VA_ARGS__);                                                    \
        else                                                                                    \
            printf(full, __VA_ARGS__);                                                          \
    } while (0)
        switch (conv) {
        case 'd':
        case 'i':
            arg = NEXT();
            OUT("jd", arg_int(arg));
            break;
        case 'o':
        case 'u':
        case 'x':
        case 'X': {
            arg = NEXT();
            char sfx[3] = {'j', conv, 0};
            snprintf(full, sizeof full, "%s%s", spec, sfx);
            uintmax_t v = arg_uint(arg);
            if (have_w && have_p)
                printf(full, width, prec, v);
            else if (have_w)
                printf(full, width, v);
            else if (have_p)
                printf(full, prec, v);
            else
                printf(full, v);
            break;
        }
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': {
            arg = NEXT();
            char sfx[3] = {'L', conv, 0};
            snprintf(full, sizeof full, "%s%s", spec, sfx);
            long double v = arg_float(arg);
            if (have_w && have_p)
                printf(full, width, prec, v);
            else if (have_w)
                printf(full, width, v);
            else if (have_p)
                printf(full, prec, v);
            else
                printf(full, v);
            break;
        }
        case 'c':
            arg = NEXT();
            OUT("c", arg[0]);
            break;
        case 's':
            arg = NEXT();
            OUT("s", arg);
            break;
        case 'b': {
            arg = NEXT();
            // 幅・精度は使わない（ふつうは付けない）
            print_b(arg);
            break;
        }
        case 'q':
            print_q(NEXT());
            break;
        default:
            fprintf(stderr, "printf: %%%c: invalid conversion specification\n", conv);
            exit(1);
        }
    }
    return used;
#undef NEXT
#undef OUT
}

int main(int argc, char **argv)
{
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        fprintf(stderr, "printf: missing operand\nTry 'printf --help' for more information.\n");
        return 1;
    }
    const char *fmt = argv[i++];
    int left = argc - i;
    char **args = argv + i;
    do {
        int used = run(fmt, left, args);
        if (used == 0 || stop)
            break;
        if (used > left)
            used = left;
        args += used;
        left -= used;
    } while (left > 0);
    return status;
}
