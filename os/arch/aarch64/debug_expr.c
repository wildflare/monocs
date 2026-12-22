// デバッガーの式（print）: 変数・* & -> . [] + - 数・レジスタ

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "exception.h"
#include "debug_int.h"

static char tpool[4096];
size_t dbg_tpool_used;

static const char *ptr_to(const char *t)
{
    size_t n = strlen(t) + 2;
    if (dbg_tpool_used + n > sizeof tpool)
        return "pv";
    char *p = tpool + dbg_tpool_used;
    p[0] = 'p';
    strcpy(p + 1, t);
    dbg_tpool_used += n;
    return p;
}

void dbg_skip_ws(Parser *p)
{
    while (*p->s == ' ' || *p->s == '\t')
        p->s++;
}

static bool lookup_var(const char *name, Val *v)
{
    Frame fr[64];
    int n = dbg_frames(fr, 64);
    if (n > 0) {
        int k = dbg.frame_sel < n ? dbg.frame_sel : n - 1;
        int cnt;
        const char *st;
        const DbgVar *vars = dbg_vars_of(dbg.img, dbg_fn_of(fr[k].pc), &cnt, &st);
        for (int i = cnt - 1; vars && i >= 0; i--)
            if (!strcmp(vars[i].name, name)) {
                const char *bar = strchr(vars[i].type, '|');
                *v = (Val){bar ? bar + 1 : "x0", st, fr[k].fp + (uint64_t)vars[i].addr, true, {0}};
                return true;
            }
    }
    int cnt;
    const char *st;
    const DbgVar *vars;
    for (int g = 0; (vars = dbg_global_table(dbg.img, g, &cnt, &st)); g++)
        for (int i = 0; i < cnt; i++)
            if (!strcmp(vars[i].name, name)) {
                const char *bar = strchr(vars[i].type, '|');
                *v = (Val){bar ? bar + 1 : "x0", st, (uint64_t)vars[i].addr, true, {0}};
                return true;
            }
    void *fa = slimcc_symbol(dbg.img, name);
    if (fa) {
        *v = (Val){"F", nullptr, (uint64_t)fa, true, {0}};
        return true;
    }
    return false;
}

// 整数の値（imm か、番地から）
static bool as_int(const Val *v, int64_t *out)
{
    uint8_t b[8] = {0};
    int64_t sz = dbg_t_size(v->t, v->st);
    if (!strchr("bcCiup", *v->t) || sz <= 0 || sz > 8)
        return false;
    if (v->lval) {
        if (!dbg_mem_read(v->addr, b, (uint64_t)sz))
            return false;
    } else {
        memcpy(b, v->imm, (size_t)sz);
    }
    uint64_t u = 0;
    memcpy(&u, b, (size_t)sz);
    *out = (*v->t == 'i' || *v->t == 'c') && sz < 8 ? dbg_sext(u, (int)sz * 8) : (int64_t)u;
    return true;
}

static void set_int(Val *v, int64_t x)
{
    *v = (Val){"i8", nullptr, 0, false, {0}};
    memcpy(v->imm, &x, 8);
}

static bool parse_primary(Parser *p, Val *v)
{
    dbg_skip_ws(p);
    const char *s = p->s;
    if (*s == '(') {
        p->s++;
        if (!dbg_parse_expr(p, v))
            return false;
        dbg_skip_ws(p);
        if (*p->s != ')') {
            p->err = "expected ')'";
            return false;
        }
        p->s++;
        return true;
    }
    if (isdigit((unsigned char)*s)) {
        char *e;
        int64_t x = (int64_t)strtoull(s, &e, 0);
        p->s = e;
        set_int(v, x);
        return true;
    }
    if (*s == '$') {
        s++;
        size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789");
        char r[8];
        snprintf(r, sizeof r, "%.*s", (int)(n < 7 ? n : 7), s);
        p->s = s + n;
        int64_t x;
        if (!dbg_cur_f) {
            p->err = "the program is not stopped";
            return false;
        }
        if (!strcmp(r, "pc"))
            x = (int64_t)dbg_cur_f->elr;
        else if (!strcmp(r, "sp"))
            x = (int64_t)((uint64_t)dbg_cur_f + sizeof *dbg_cur_f);
        else if (!strcmp(r, "fp"))
            x = (int64_t)dbg_cur_f->x[29];
        else if (!strcmp(r, "lr"))
            x = (int64_t)dbg_cur_f->x[30];
        else if (r[0] == 'x' && isdigit((unsigned char)r[1]) && atoi(r + 1) <= 30)
            x = (int64_t)dbg_cur_f->x[atoi(r + 1)];
        else {
            p->err = "unknown register";
            return false;
        }
        set_int(v, x);
        return true;
    }
    if (isalpha((unsigned char)*s) || *s == '_') {
        size_t n = 1;
        while (isalnum((unsigned char)s[n]) || s[n] == '_')
            n++;
        char name[128];
        snprintf(name, sizeof name, "%.*s", (int)(n < 127 ? n : 127), s);
        p->s = s + n;
        if (!lookup_var(name, v)) {
            static char msg[160];
            snprintf(msg, sizeof msg, "No symbol \"%s\" in current context.", name);
            p->err = msg;
            return false;
        }
        return true;
    }
    p->err = "a syntax error in expression";
    return false;
}

// 値の場所の中身を、ポインタ（*）として
static bool deref(Parser *p, Val *v)
{
    int64_t a;
    if (*v->t == 'a') {         // 配列は最初の要素へ
        const char *c = strchr(v->t, ':');
        *v = (Val){c ? c + 1 : "x0", v->st, v->addr, true, {0}};
        return true;
    }
    if (*v->t != 'p' || !as_int(v, &a)) {
        p->err = "Attempt to take contents of a non-pointer value.";
        return false;
    }
    if (v->t[1] == 'v') {
        p->err = "Attempt to take contents of a void pointer.";
        return false;
    }
    *v = (Val){v->t + 1, v->st, (uint64_t)a, true, {0}};
    return true;
}

static bool parse_postfix(Parser *p, Val *v)
{
    if (!parse_primary(p, v))
        return false;
    for (;;) {
        dbg_skip_ws(p);
        if (*p->s == '[') {
            p->s++;
            Val idx;
            if (!dbg_parse_expr(p, &idx))
                return false;
            dbg_skip_ws(p);
            if (*p->s != ']') {
                p->err = "expected ']'";
                return false;
            }
            p->s++;
            int64_t i;
            if (!as_int(&idx, &i)) {
                p->err = "the index is not an integer";
                return false;
            }
            if (!deref(p, v))
                return false;
            v->addr += (uint64_t)(i * dbg_t_size(v->t, v->st));
        } else if (*p->s == '.' || (p->s[0] == '-' && p->s[1] == '>')) {
            bool arrow = *p->s == '-';
            p->s += arrow ? 2 : 1;
            dbg_skip_ws(p);
            size_t n = 0;
            while (isalnum((unsigned char)p->s[n]) || p->s[n] == '_')
                n++;
            char name[128];
            snprintf(name, sizeof name, "%.*s", (int)(n < 127 ? n : 127), p->s);
            p->s += n;
            if (arrow && !deref(p, v))
                return false;
            int64_t off;
            const char *mt;
            if (*v->t != 's' || !v->lval) {
                p->err = "Attempt to extract a component of a value that is not a structure.";
                return false;
            }
            if (!dbg_find_member(v->t, v->st, name, &off, &mt, 0)) {
                static char msg[160];
                snprintf(msg, sizeof msg, "There is no member named %s.", name);
                p->err = msg;
                return false;
            }
            v->t = mt;
            v->addr += (uint64_t)off;
        } else {
            return true;
        }
    }
}

static bool parse_unary(Parser *p, Val *v)
{
    dbg_skip_ws(p);
    char c = *p->s;
    if (c == '*' || c == '&' || c == '-') {
        p->s++;
        if (!parse_unary(p, v))
            return false;
        if (c == '*')
            return deref(p, v);
        if (c == '&') {
            if (!v->lval) {
                p->err = "Attempt to take address of value not located in memory.";
                return false;
            }
            uint64_t a = v->addr;
            const char *t = ptr_to(v->t);
            *v = (Val){t, v->st, 0, false, {0}};
            memcpy(v->imm, &a, 8);
            return true;
        }
        int64_t x;
        if (!as_int(v, &x)) {
            p->err = "the value is not an integer";
            return false;
        }
        set_int(v, -x);
        return true;
    }
    return parse_postfix(p, v);
}

// + - だけ（ポインタ + 整数は要素の大きさで）
bool dbg_parse_expr(Parser *p, Val *v)
{
    if (!parse_unary(p, v))
        return false;
    for (;;) {
        dbg_skip_ws(p);
        char c = *p->s;
        if ((c != '+' && c != '-') || p->s[1] == '>')
            return true;
        p->s++;
        Val r;
        if (!parse_unary(p, &r))
            return false;
        int64_t a, b;
        if (!as_int(&r, &b)) {
            p->err = "the right side is not an integer";
            return false;
        }
        if (*v->t == 'p' && as_int(v, &a)) {
            int64_t es = dbg_t_size(v->t + 1, v->st);
            uint64_t x = (uint64_t)(a + (c == '+' ? b : -b) * (es ? es : 1));
            const char *t = v->t, *st = v->st;
            *v = (Val){t, st, 0, false, {0}};
            memcpy(v->imm, &x, 8);
        } else if (as_int(v, &a)) {
            set_int(v, c == '+' ? a + b : a - b);
        } else {
            p->err = "the left side is not an integer";
            return false;
        }
    }
}
