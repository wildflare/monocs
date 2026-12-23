// 値と文字列、数の表示と読み取り
#include "basic.h"
#include <ctype.h>
#include <math.h>

Value num(double d, int type) { return (Value){.type = type, .d = d}; }
Value str(Str *s) { return (Value){.type = VT_STR, .s = s}; }

// ---- 文字列 ----
//
// 式の途中で作った文字列は temps に並べ、文が終わったら参照を 1 つ外す。変数に入れたものは変数の参照が残る。
// 変数から外した古い文字列も temps に入れる（同じ文の中でまだ使っているかもしれないので、すぐには捨てない）。

static Str **temps;
static int temps_cap;
int ntemps;

void str_later(Str *s)
{
    if (!s)
        return;
    if (ntemps == temps_cap) {
        temps_cap = temps_cap ? temps_cap * 2 : 64;
        temps = realloc(temps, temps_cap * sizeof(*temps));
    }
    temps[ntemps++] = s;
}

void str_sweep(void)
{
    while (ntemps) {
        Str *s = temps[--ntemps];
        if (--s->refs == 0)
            free(s);
    }
}

Str *str_alloc(int len)
{
    Str *s = malloc(sizeof(Str) + len + 1);
    if (!s)
        err(E_MEMORY);
    s->refs = 1;
    s->len = s->chars = len;
    str_later(s);
    return s;
}

static int count_chars(const char *s, int len)
{
    int n = 0;
    for (int i = 0; i < len; i++)
        n += (s[i] & 0xC0) != 0x80;
    return n;
}

Str *str_done(Str *s)
{
    s->s[s->len] = '\0';
    s->chars = count_chars(s->s, s->len);
    return s;
}

Str *str_new(const char *p, int len)
{
    Str *s = str_alloc(len);
    memcpy(s->s, p, len);
    return str_done(s);
}

Str *str_static(const char *p, int len)
{
    Str *s = malloc(sizeof(Str) + len + 1);
    s->refs = STATIC_REF;
    s->len = len;
    memcpy(s->s, p, len);
    return str_done(s);
}

int str_offset(const Str *s, int n)
{
    if (n >= s->chars)
        return s->len;
    if (s->chars == s->len)
        return n;
    int i = 0;
    for (; i < s->len; i++)
        if ((s->s[i] & 0xC0) != 0x80 && n-- == 0)
            break;
    return i;
}

int utf8_len(unsigned char c) { return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

int utf8_decode(const char *s, int *len)
{
    unsigned char c = *s;
    int n = utf8_len(c), v = n == 1 ? c : c & (0x7F >> n);
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) {        // 途中で切れている
            *len = 1;
            return c;
        }
        v = v << 6 | (s[i] & 0x3F);
    }
    *len = n;
    return v;
}

int utf8_encode(char *o, int c)
{
    if (c < 0x80)
        return o[0] = c, 1;
    if (c < 0x800)
        return o[0] = 0xC0 | c >> 6, o[1] = 0x80 | (c & 63), 2;
    if (c < 0x10000)
        return o[0] = 0xE0 | c >> 12, o[1] = 0x80 | (c >> 6 & 63), o[2] = 0x80 | (c & 63), 3;
    return o[0] = 0xF0 | c >> 18, o[1] = 0x80 | (c >> 12 & 63), o[2] = 0x80 | (c >> 6 & 63), o[3] = 0x80 | (c & 63), 4;
}

// ---- 数 ----

int to_int16(double d)
{
    d = floor(d + 0.5);
    if (!(d >= -32768 && d <= 32767))
        err(E_OVERFLOW);
    return (int)d;
}

double fit(int type, double d)
{
    if (type == VT_INT)
        return to_int16(d);
    if (type == VT_SNG)
        d = (float)d;
    if (!isfinite(d))
        err(E_OVERFLOW);
    return d;
}

// 単精度は 6 桁、倍精度は 16 桁。小数点の形で桁に入りきらなければ E（倍精度は D）の形
int fmt_number(char *out, const Value *v)
{
    char *o = out;
    double d = v->d;
    *o++ = d < 0 ? '-' : ' ';
    if (v->type == VT_INT || d == 0)
        return o - out + sprintf(o, "%d", abs((int)d));
    int max = v->type == VT_DBL ? 16 : 6;
    char e[40], dig[24];
    sprintf(e, "%.*e", max - 1, fabs(d));       // d.ddddde+XX
    int n = 0, ex = atoi(strchr(e, 'e') + 1) + 1;       // 値は 0.dig × 10^ex
    for (char *p = e; *p != 'e'; p++)
        if (*p != '.')
            dig[n++] = *p;
    while (n > 1 && dig[n - 1] == '0')
        n--;
    dig[n] = '\0';
    if (ex > max || (ex <= 0 && n - ex > max)) {
        o += sprintf(o, "%c%s%s%c%c%02d", dig[0], n > 1 ? "." : "", dig + 1, v->type == VT_DBL ? 'D' : 'E',
                     ex - 1 < 0 ? '-' : '+', abs(ex - 1));
    } else if (ex <= 0) {
        o += sprintf(o, ".%.*s%s", -ex, "0000000000000000", dig);
    } else if (n <= ex) {
        o += sprintf(o, "%s%.*s", dig, ex - n, "0000000000000000");
    } else {
        o += sprintf(o, "%.*s.%s", ex, dig, dig + ex);
    }
    return o - out;
}

// 数を読む（符号も受ける）。&H・&O、終わりの % ! #、指数の E・D。空白は飛ばさない
double parse_number(const char *s, const char **end, int *type)
{
    const char *p = s;
    *end = s;
    *type = VT_INT;
    if (*p == '&') {
        int c = toupper((unsigned char)p[1]), base = c == 'H' ? 16 : 8;
        p += c == 'H' || c == 'O' ? 2 : 1;
        unsigned v = 0;
        const char *q = p;
        for (;; q++) {
            int x = isdigit((unsigned char)*q) ? *q - '0' : isxdigit((unsigned char)*q) ? toupper((unsigned char)*q) - 'A' + 10 : 99;
            if (x >= base)
                break;
            v = v * base + x;
            if (v > 0xFFFF)
                err(E_OVERFLOW);
        }
        if (q == p)
            return 0;
        *end = q;
        return (int16_t)v;
    }
    char buf[80];
    int n = 0, digits = 0;
    bool real = false, dbl = false;
    if (*p == '+' || *p == '-')
        buf[n++] = *p++;
    for (; isdigit((unsigned char)*p) || (*p == '.' && !real); p++) {
        if (*p == '.')
            real = true;
        else
            digits++;
        if (n < 60)
            buf[n++] = *p;
    }
    if (!digits)
        return 0;
    int c = toupper((unsigned char)*p);
    if (c == 'E' || c == 'D') {
        const char *q = p + 1 + (p[1] == '+' || p[1] == '-');
        if (isdigit((unsigned char)*q)) {
            buf[n++] = 'e';
            for (p++; p < q || isdigit((unsigned char)*p); p++)
                if (n < 78)
                    buf[n++] = *p;
            real = true;
            dbl = c == 'D';
        }
    }
    buf[n] = '\0';
    double d = strtod(buf, NULL);
    if (*p == '%' || *p == '!' || *p == '#') {
        *type = *p == '%' ? VT_INT : *p == '!' ? VT_SNG : VT_DBL;
        p++;
    } else if (dbl || digits > 7) {
        *type = VT_DBL;
    } else if (real || fabs(d) > 32767) {
        *type = VT_SNG;
    }
    *end = p;
    return fit(*type, d);
}
