// デバッガーの値の表示: 型の形（cc/gen_debug.c の type_desc）を読み、メモリの値を C の書き方で出す

#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "debug_int.h"

// ---- 型の形（cc/gen_debug.c の type_desc）----

static const char *struct_entry(const char *st, int k)
{
    if (!st || !*st)
        return nullptr;
    for (; k > 0; k--) {
        st = strchr(st, ';');
        if (!st)
            return nullptr;
        st++;
    }
    return *st == 'S' ? st : nullptr;
}

static const char *t_skip(const char *t)
{
    switch (*t) {
    case 'p': return t_skip(t + 1);
    case 'a': {
        const char *c = strchr(t, ':');
        return c ? t_skip(c + 1) : t + strlen(t);
    }
    case 'i': case 'u': case 's': case 'x':
        t++;
        while (isdigit((unsigned char)*t))
            t++;
        return t;
    case '\0': return t;
    default: return t + 1;
    }
}

int64_t dbg_t_size(const char *t, const char *st)
{
    switch (*t) {
    case 'v': case 'b': case 'c': case 'C': case 'F': return 1;
    case 'i': case 'u': case 'x': return strtoll(t + 1, nullptr, 10);
    case 'f': return 4;
    case 'd': return 8;
    case 'L': return 16;
    case 'p': return 8;
    case 'a': {
        char *e;
        int64_t n = strtoll(t + 1, &e, 10);
        return *e == ':' ? n * dbg_t_size(e + 1, st) : 0;
    }
    case 's': {
        const char *e = struct_entry(st, atoi(t + 1));
        return e ? strtoll(e + 1, nullptr, 10) : 0;
    }
    default: return 0;
    }
}

// 構造体のメンバー: name を探す。見つかれば位置と型（無名のメンバーの中も）
bool dbg_find_member(const char *t, const char *st, const char *name, int64_t *off, const char **mt, int depth)
{
    if (*t != 's' || depth > 8)
        return false;
    const char *e = struct_entry(st, atoi(t + 1));
    if (!e || !(e = strchr(e, '{')))
        return false;
    e++;
    while (*e && *e != '}') {
        const char *at = strchr(e, '@');
        if (!at)
            return false;
        size_t nl = (size_t)(at - e);
        char *c;
        int64_t o = strtoll(at + 1, &c, 10);
        if (*c != ':')
            return false;
        const char *ty = c + 1;
        const char *next = *ty == 'k' ? ty + strcspn(ty, ",}") : t_skip(ty);
        if (nl == strlen(name) && !memcmp(e, name, nl) && *ty != 'k') {
            *off = o;
            *mt = ty;
            return true;
        }
        if (nl == 0 && *ty == 's') {
            int64_t o2;
            if (dbg_find_member(ty, st, name, &o2, mt, depth + 1)) {
                *off = o + o2;
                return true;
            }
        }
        e = *next == ',' ? next + 1 : next;
    }
    return false;
}

static void out_put(Out *o, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->len, o->len < o->cap ? o->cap - o->len : 0, fmt, ap);
    va_end(ap);
    if (n > 0)
        o->len = o->len + (size_t)n < o->cap ? o->len + (size_t)n : o->cap - 1;
}

static void quote(Out *o, const char *s, size_t n, bool more)
{
    out_put(o, "\"");
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\')
            out_put(o, "\\%c", c);
        else if (c == '\n')
            out_put(o, "\\n");
        else if (c == '\t')
            out_put(o, "\\t");
        else if (c < 0x20 || c == 0x7f)
            out_put(o, "\\%03o", c);
        else
            out_put(o, "%c", c);
    }
    out_put(o, more ? "\"..." : "\"");
}

static void show_char(Out *o, int v)
{
    if (v >= 0x20 && v < 0x7f)
        out_put(o, "%d '%s%c'", v, v == '\'' || v == '\\' ? "\\" : "", v);
    else if (v == '\n')
        out_put(o, "%d '\\n'", v);
    else if (v == 0)
        out_put(o, "0 '\\000'");
    else
        out_put(o, "%d '\\%03o'", v, v & 0xff);
}

static void show_str_at(Out *o, uint64_t p)
{
    char s[201];
    size_t k = 0;
    while (k < 200 && dbg_mem_read(p + k, &s[k], 1) && s[k])
        k++;
    if (k == 0 && !dbg_readable(p, 1)) {
        out_put(o, " <error: cannot read>");
        return;
    }
    out_put(o, " ");
    quote(o, s, k, k == 200);
}

static void show_scalar(Out *o, const char *t, const char *st, const uint8_t *b)
{
    uint64_t u = 0;
    int64_t sz = dbg_t_size(t, st);
    if (sz > 0 && sz <= 8)
        memcpy(&u, b, (size_t)sz);
    switch (*t) {
    case 'b': out_put(o, "%s", u ? "true" : "false"); return;
    case 'c': show_char(o, (int)(int8_t)u); return;
    case 'C': show_char(o, (int)(uint8_t)u); return;
    case 'i': {
        int64_t s = sz >= 8 ? (int64_t)u : dbg_sext(u, (int)sz * 8);
        if (sz == 1)
            show_char(o, (int)s);
        else
            out_put(o, "%" PRId64, s);
        return;
    }
    case 'u':
        if (sz == 1)
            show_char(o, (int)u);
        else
            out_put(o, "%" PRIu64, u);
        return;
    case 'f': {
        float x;
        memcpy(&x, b, 4);
        out_put(o, "%.9g", (double)x);
        return;
    }
    case 'd': {
        double x;
        memcpy(&x, b, 8);
        out_put(o, "%.17g", x);
        return;
    }
    case 'L': {
        long double x;
        memcpy(&x, b, 16);
        out_put(o, "%Lg", x);
        return;
    }
    case 'p': {
        out_put(o, "0x%" PRIx64, u);
        if (t[1] == 'c' || t[1] == 'C')
            show_str_at(o, u);
        else if (t[1] == 'F' && dbg_in_image(u))
            out_put(o, " <%s>", dbg_fn_name(u));
        else if (u && dbg_in_image(u) && dbg_fn_of(u) == u)
            out_put(o, " <%s>", dbg_fn_name(u));
        return;
    }
    case 'F': out_put(o, "{function} <%s>", dbg_fn_name(u)); return;
    default: out_put(o, "<%" PRId64 " bytes>", sz); return;
    }
}

void dbg_show(Out *o, const char *t, const char *st, uint64_t addr, const uint8_t *imm, int depth)
{
    if (o->len + 8 >= o->cap)
        return;
    if (*t == 'a') {
        char *e;
        int64_t n = strtoll(t + 1, &e, 10);
        const char *et = *e == ':' ? e + 1 : "x0";
        if (*et == 'c' || *et == 'C') {     // char の配列は文字列で
            char s[201];
            int64_t k = n < 200 ? n : 200;
            if (!dbg_mem_read(addr, s, (uint64_t)k)) {
                out_put(o, "<error: cannot read>");
                return;
            }
            const char *z = memchr(s, 0, (size_t)k);
            size_t len = z ? (size_t)(z - s) : (size_t)k;
            quote(o, s, len, len == (size_t)k && n > k);
            return;
        }
        int64_t es = dbg_t_size(et, st);
        out_put(o, "{");
        int64_t lim = n < 200 ? n : 200;
        for (int64_t i = 0; i < lim; i++) {
            if (i)
                out_put(o, ", ");
            dbg_show(o, et, st, addr + (uint64_t)(i * es), nullptr, depth + 1);
            if (o->len + 8 >= o->cap)
                break;
        }
        out_put(o, n > lim ? "...}" : "}");
        return;
    }
    if (*t == 's') {
        const char *e = struct_entry(st, atoi(t + 1));
        if (!e || !(e = strchr(e, '{')) || depth > 6) {
            out_put(o, "{...}");
            return;
        }
        e++;
        out_put(o, "{");
        bool first = true;
        while (*e && *e != '}') {
            const char *at = strchr(e, '@');
            if (!at)
                break;
            char *c;
            int64_t off = strtoll(at + 1, &c, 10);
            const char *ty = c + 1;
            const char *next = *ty == 'k' ? ty + strcspn(ty, ",}") : t_skip(ty);
            if (!first)
                out_put(o, ", ");
            first = false;
            if (at > e)
                out_put(o, "%.*s = ", (int)(at - e), e);
            if (*ty == 'k') {           // ビットフィールド: kビットの位置.幅.(s|u)
                int bo = 0, bw = 0;
                char su = 'u';
                sscanf(ty + 1, "%d.%d.%c", &bo, &bw, &su);
                uint64_t v = 0;
                int nb = (bo + bw + 7) / 8;
                if (nb > 8 || !dbg_mem_read(addr + (uint64_t)off, &v, (uint64_t)nb)) {
                    out_put(o, "?");
                } else {
                    v = bw >= 64 ? v >> bo : (v >> bo) & ((1ull << bw) - 1);
                    if (su == 's' && bw < 64)
                        out_put(o, "%" PRId64, dbg_sext(v, bw));
                    else
                        out_put(o, "%" PRIu64, v);
                }
            } else {
                dbg_show(o, ty, st, addr + (uint64_t)off, nullptr, depth + 1);
            }
            e = *next == ',' ? next + 1 : next;
            if (o->len + 8 >= o->cap)
                break;
        }
        out_put(o, "}");
        return;
    }
    uint8_t b[16] = {0};
    int64_t sz = dbg_t_size(t, st);
    if (imm) {
        memcpy(b, imm, sz > 0 && sz <= 16 ? (size_t)sz : 0);
    } else if (sz <= 0 || sz > 16 || !dbg_mem_read(addr, b, (uint64_t)sz)) {
        out_put(o, "<error: cannot read 0x%" PRIx64 ">", addr);
        return;
    }
    show_scalar(o, t, st, b);
}
