// 式を C に直す。計算の順番に一時変数の行を出し（out）、結果の C の式を返す。
// 計算のしかたと丸めは expr.c・func.c と同じになるようにしてある（変えるときは両方を。tools/test/basic/native_test.py）
#include "comp.h"
#include <stdarg.h>
#include <math.h>
#include <stddef.h>

#define EXACT 16777216.0        // float でぴったり表せる整数の範囲
#define BAD   "BAIL(%d);"       // この文をインタプリタに任せる

static Opd parse(int min);

// ---- 値を作る・形を変える ----

static Opd opd(Kind k, const char *format, ...)
{
    Opd o = {.k = k};
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(o.s, sizeof(o.s), format, ap);
    va_end(ap);
    if (n >= (int)sizeof(o.s))
        cannot();
    return o;
}

static Opd integer(double lo, double hi, const char *format, ...)
{
    Opd o = {.k = O_INT, .lo = lo, .hi = hi, .nonzero = lo > 0 || hi < 0};
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(o.s, sizeof(o.s), format, ap);
    va_end(ap);
    if (n >= (int)sizeof(o.s))
        cannot();
    return o;
}

static const char *const ctypes[] = {"int", "int", "float", "double", "double", "void *"};

Opd settle(Opd o)
{
    int t = new_temp();
    out("%s t%d=%s;", ctypes[o.k], t, o.s);
    snprintf(o.s, sizeof(o.s), "t%d", t);
    return o;
}

static Opd as_int(Opd o)        // 真偽を 0・-1 の整数に
{
    return o.k == O_BOOL ? integer(-1, 0, "(-%s)", o.s) : o;
}

Opd checked(Opd o)       // 無限大・NaN なら Overflow
{
    if (!o.raw)
        return o;
    if (o.k == O_SNG)
        out("if(!(fabsf(%s)<=0x1.fffffep127f))" BAD, o.s, cur_id);
    else
        out("if(!(fabs(%s)<=0x1.fffffffffffffp1023))" BAD, o.s, cur_id);
    o.raw = false;
    return o;
}

static Opd as_float(Opd o)
{
    o = as_int(o);
    if (o.k == O_INT) {
        Opd r = opd(O_SNG, "((float)%s)", o.s);
        r.nonzero = o.nonzero;
        return r;
    }
    if (o.k == O_SNG)
        return o;
    // 倍精度から（変数に入れるとき・CSNG）
    Opd r = settle(opd(O_SNG, "(float)%s", checked(o).s));
    r.raw = true;
    return checked(r);
}

static Opd as_double(Opd o)
{
    o = as_int(o);
    if (o.k == O_DBL || o.k == O_VAL)
        return o;
    Opd r = opd(O_DBL, "((double)%s)", o.s);
    r.raw = o.raw;
    r.nonzero = o.nonzero;
    return r;
}

// 0.5 を足して切り下げる。±65536 くらいまでなら int で計算できる
static Opd rounded(Opd o, double lo, double hi)
{
    o = as_double(o);           // 無限大・NaN は、下の範囲の外になる
    int t = new_temp(), i = new_temp();
    out("double t%d=%s+0.5;if(!(t%d>=%.0f&&t%d<%.0f))" BAD "int t%d=(int)t%d;t%d-=t%d>t%d;", t, o.s, t, lo, t, hi + 1, cur_id,
        i, t, i, i, t);
    return integer(lo, hi, "t%d", i);
}

Opd in_range(Opd o, double lo, double hi)
{
    o = as_int(o);
    if (o.k == O_STR)
        cannot();
    if (o.k != O_INT)
        return rounded(o, lo, hi);
    if (o.lo < lo || o.hi > hi) {
        o = settle(o);
        out("if(%s<%.0f||%s>%.0f)" BAD, o.s, lo, o.s, hi, cur_id);
        o.lo = o.lo < lo ? lo : o.lo;
        o.hi = o.hi > hi ? hi : o.hi;
    }
    return o;
}

Opd as_int16(Opd o) { return in_range(o, -32768, 32767); }

void to_type(const Opd *o, int type, char *s, int size)
{
    if ((o->k == O_STR) != (type == VT_STR))
        cannot();
    Opd r = type == VT_INT ? as_int16(*o) : type == VT_SNG ? checked(as_float(*o)) : type == VT_DBL ? checked(as_double(*o)) : *o;
    snprintf(s, size, "%s", r.s);
}

static Opd from_type(int type, const char *s)
{
    if (type == VT_INT)
        return integer(-32768, 32767, "%s", s);
    return opd(type == VT_SNG ? O_SNG : type == VT_DBL ? O_DBL : O_STR, "%s", s);
}

// ---- 変数 ----

// DEF FN の仮引数。関数の中から関数を呼んだときは、内側から外側の順に探す（インタプリタと同じ見え方になる）
typedef struct { Name *n; int type; Opd value; } Bound;
static Bound bound[32];
static int nbound, fn_depth;

void c_expr_reset(void) { nbound = fn_depth = 0; }

// 配列の要素。cp は ( の次
static Lval element(Name *n, int type)
{
    int nd = 0, sub[8];
    do {
        if (nd == 8)
            cannot();
        Opd o = as_int16(c_expr_num());
        out("unsigned t%d=%s-OB;", sub[nd++] = new_temp(), o.s);    // OPTION BASE を引く
    } while (c_accept(','));
    c_expect(')');
    // 範囲の外（まだない配列は大きさが 0）はインタプリタに任せる。C の変数 a12_0 などは要素の数
    int a = name_slot(n, type, true, nd), at = sub[0];
    out("if(");
    for (int i = 0; i < nd; i++)
        out("%st%d>=a%d_%d", i ? "||" : "", sub[i], a, i);
    out(")" BAD, cur_id);
    for (int i = 1; i < nd; i++) {
        int t = new_temp();
        out("unsigned t%d=t%d*a%d_%d+t%d;", t, at, a, i, sub[i]);
        at = t;
    }
    Lval v = {.type = type};
    snprintf(v.s, sizeof(v.s), "a%d[t%d]", a, at);
    return v;
}

Lval c_lvalue(void)
{
    if (cp->op != T_VAR)
        cannot();
    Name *n = cp->n;
    int type = cvar_type(n, cp->type);
    cp++;
    if (c_accept('('))
        return element(n, type);
    Lval v = {.type = type, .local = true};
    snprintf(v.s, sizeof(v.s), "v%d", name_slot(n, type, false, 0));
    return v;
}

static Opd variable(void)
{
    if (cp[1].op != '(') {
        int type = cvar_type(cp->n, cp->type);
        for (int i = nbound - 1; i >= 0; i--) {
            if (bound[i].n == cp->n && bound[i].type == type) {
                cp++;
                return bound[i].value;
            }
        }
    }
    Lval v = c_lvalue();
    if (v.type == VT_STR)
        return settle(opd(O_STR, "%s?%s:EMPTY", v.s, v.s));
    if (v.local)
        return from_type(v.type, v.s);
    char s[100];
    snprintf(s, sizeof(s), "%s%s", v.type == VT_INT ? "(int)" : v.type == VT_SNG ? "(float)" : "", v.s);
    return settle(from_type(v.type, s));
}

// FNA(x): 本体をその場に展開する
static Opd call_user(void)
{
    Name *n = cp->n;
    int type = cvar_type(n, cp->type);
    cp++;
    Tok *p = find_def(n, type);
    if (fn_depth == 6)
        cannot();
    int base = nbound;
    Bound arg[8];
    int na = 0;
    if (p->op == '(') {
        p++;
        c_expect('(');
        for (;; p++) {
            if (p->op != T_VAR || na == 8)
                cannot();
            int t = cvar_type(p->n, p->type);
            Opd o = c_expr();
            char s[240];
            to_type(&o, t, s, sizeof(s));
            arg[na++] = (Bound){p->n, t, settle(from_type(t, s))};
            p++;
            if (p->op == ')')
                break;
            if (p->op != ',')
                cannot();
            c_expect(',');
        }
        p++;
        c_expect(')');
    }
    if (p->op != '=' || base + na > 32)
        cannot();
    out("if(!rt_defined((void*)%#lx,(void*)%#lx))" BAD, (long)&n->fn[type], (long)(p + 1), cur_id);    // その DEF FN がもう動いたか
    memcpy(&bound[base], arg, na * sizeof(Bound));
    nbound = base + na;
    Tok *back = cp;
    cp = p + 1;
    fn_depth++;
    Opd r = c_expr();
    fn_depth--;
    if (!c_at_end())
        cannot();
    cp = back;
    nbound = base;
    char s[240];
    to_type(&r, type, s, sizeof(s));
    return settle(from_type(type, s));
}

// ---- 関数 ----

static Opd call_runtime(int op, const Opd *a, int n)
{
    static const uint16_t strings[] = {F_CHR, F_LEFT, F_MID, F_RIGHT, F_STRING, F_SPACE, F_HEX, F_OCT, F_STR, F_INKEY, F_TIME, F_DATE, 0};
    char num[3][240] = {"0", "0", "0"}, text[2][240] = {"0", "0"};
    int types = 0, ns = 0, nn = 0;
    for (int i = 0; i < n; i++) {
        int type = a[i].k == O_STR ? VT_STR : a[i].k == O_DBL ? VT_DBL : VT_SNG;
        if (a[i].k == O_VAL && op == F_STR)     // 表示の桁は型で変わる
            cannot();
        types |= type << i * 2;
        if (type == VT_STR) {
            if (ns == 2)
                cannot();
            strcpy(text[ns++], a[i].s);
        } else {
            strcpy(num[nn++], checked(as_double(a[i])).s);
        }
    }
    need_runtime();
    bool is_str = false;
    for (int i = 0; strings[i]; i++)
        is_str |= strings[i] == op;
    made_string |= is_str;
    int t = new_temp();
    out("%s t%d=%s(%d,%d,%d,%s,%s,%s,%s,%s);", is_str ? "void*" : "double", t, is_str ? "rt_str" : "rt_num", op, n, types,
        num[0], num[1], num[2], text[0], text[1]);
    switch (op) {
    case F_VAL: return opd(O_VAL, "t%d", t);
    case F_FRE:
    case F_LOF: return opd(O_DBL, "t%d", t);
    case F_RND:
    case F_TIMER: return opd(O_SNG, "((float)t%d)", t);
    case F_ASC:
    case F_INSTR: return settle(integer(0, EXACT, "(int)t%d", t));
    }
    return is_str ? opd(O_STR, "t%d", t) : settle(integer(-65536, 65536, "(int)t%d", t));
}

static Opd whole(int op, Opd o)         // INT・FIX
{
    if (o.k == O_INT)
        return o;
    o = settle(checked(o));
    int t = new_temp();
    const char *f = o.k == O_SNG ? "f" : "", *type = ctypes[o.k];
    if (op == F_INT)
        out("%s t%d=%s;if(fabs%s(t%d)<8388608){int i=(int)t%d;i-=i>t%d;t%d=i;}", type, t, o.s, f, t, t, t, t);
    else
        out("%s t%d=%s;if(fabs%s(t%d)<8388608)t%d=(int)t%d;", type, t, o.s, f, t, t, t);
    if (o.k != O_SNG)
        out("else t%d=%s(t%d);", t, op == F_INT ? "floor" : "trunc", t);
    snprintf(o.s, sizeof(o.s), "t%d", t);
    return o;
}

static Opd math(int op, Opd o)
{
    if (o.k == O_STR)
        cannot();
    o = as_int(o);
    switch (op) {
    case F_INT:
    case F_FIX: return whole(op, o);
    case F_CINT: return as_int16(o);
    case F_CSNG: return checked(as_float(o));
    case F_CDBL: return checked(as_double(o));
    case F_ABS:
        o = settle(o);
        if (o.k == O_INT)
            return settle(integer(0, fmax(fabs(o.lo), fabs(o.hi)), "%s<0?-%s:%s", o.s, o.s, o.s));
        snprintf(o.s, sizeof(o.s), o.k == O_SNG ? "fabsf(t%d)" : "fabs(t%d)", last_temp());
        return settle(o);
    case F_SGN:
        o = settle(checked(o));
        return settle(integer(-1, 1, "(%s>0)-(%s<0)", o.s, o.s));
    }
    if (o.k == O_VAL)               // 結果の型が、動かすまでわからない
        cannot();
    bool dbl = o.k == O_DBL;
    if (op == F_SQR) {
        o = settle(checked(dbl ? o : as_float(o)));
        out("if(%s<0)" BAD, o.s, cur_id);
        return settle(opd(o.k, dbl ? "sqrt(%s)" : "sqrtf(%s)", o.s));       // float でも、double で計算して丸めた値と同じ
    }
    static const struct { uint16_t op; const char *name; } names[] = {
        {F_SIN, "sin"}, {F_COS, "cos"}, {F_TAN, "tan"}, {F_ATN, "atan"}, {F_EXP, "exp"}, {F_LOG, "log"},
    };
    o = settle(checked(as_double(o)));
    if (op == F_LOG)
        out("if(%s<=0)" BAD, o.s, cur_id);
    for (int i = 0; i < 6; i++) {
        if (names[i].op == op) {
            o = settle(opd(dbl ? O_DBL : O_SNG, dbl ? "%s(%s)" : "(float)%s(%s)", names[i].name, o.s));
            o.raw = op == F_EXP || op == F_TAN;
            return o;
        }
    }
    cannot();
}

static bool is_math(int op)
{
    switch (op) {
    case F_ABS: case F_INT: case F_FIX: case F_SGN: case F_SQR: case F_SIN: case F_COS: case F_TAN: case F_ATN: case F_EXP:
    case F_LOG: case F_CINT: case F_CSNG: case F_CDBL: return true;
    }
    return false;
}

static Opd function(void)
{
    int op = cp++->op, min, max, n = 0;
    Opd a[3];
    if (op == F_INPUT || op == F_TAB || op == F_SPC)
        cannot();
    if (op == F_POINT) {
        c_expect('(');
        a[0] = settle(as_int16(c_expr_num()));
        c_expect(',');
        a[1] = as_int16(c_expr_num());
        c_expect(')');
        return settle(integer(-1, 255, "rt_point(%s,%s)", a[0].s, a[1].s));
    }
    func_arity(op, &min, &max);
    if (max && (min || cp->op == '(')) {
        c_expect('(');
        do {
            if (n == max)
                cannot();
            a[n++] = c_expr();
        } while (c_accept(','));
        c_expect(')');
        if (n < min)
            cannot();
    }
    if (op == F_LEN) {
        if (a[0].k != O_STR)
            cannot();
        return settle(integer(0, EXACT, "((int*)%s)[%d]", a[0].s, (int)(offsetof(Str, chars) / 4)));
    }
    if (op == F_RND && (!n || (a[0].k == O_INT && a[0].lo > 0)))
        return settle(opd(O_SNG, "(float)rnd(1)"));
    return is_math(op) ? math(op, a[0]) : call_runtime(op, a, n);
}

// ---- 演算 ----

static Opd number(const Tok *t)
{
    if (t->type != VT_DBL && t->d == floor(t->d) && fabs(t->d) <= EXACT)
        return integer(t->d, t->d, t->d < 0 ? "(%.0f)" : "%.0f", t->d);
    Opd o = t->type == VT_DBL ? opd(O_DBL, "%a", t->d) : opd(O_SNG, "%af", t->d);
    o.nonzero = t->d != 0;
    return o;
}

static Opd negate(Opd o)
{
    if (o.k == O_STR)
        cannot();
    o = as_int(o);
    Opd r = opd(o.k, "(-%s)", o.s);
    r.lo = -o.hi;
    r.hi = -o.lo;
    r.raw = o.raw;
    r.nonzero = o.nonzero;
    return r;
}

static Opd primary(void)
{
    switch (cp->op) {
    case T_NUM: return number(cp++);
    case T_STR: return opd(O_STR, "((void*)%#lx)", (long)cp++->s);
    case T_VAR: return variable();
    case T_FN: return call_user();
    case '(': {
        cp++;
        Opd o = parse(0);
        c_expect(')');
        return o;
    }
    case '-': cp++; return negate(parse(OP_NEG));
    case '+': cp++; return parse(OP_NEG);
    case K_NOT: {
        cp++;
        Opd o = parse(OP_NOT);
        if (o.k == O_BOOL)
            return opd(O_BOOL, "(!%s)", o.s);
        return integer(-32768, 32767, "(~%s)", as_int16(o).s);
    }
    }
    if (cp->op >= F_FIRST)
        return function();
    cannot();
}

static Opd compare(int op, Opd a, Opd b)
{
    const char *c = op == '=' ? "==" : op == '<' ? "<" : op == '>' ? ">" : op == T_LE ? "<=" : op == T_GE ? ">=" : "!=";
    if (a.k == O_STR)
        return opd(O_BOOL, "(rt_compare(%s,%s)%s0)", a.s, b.s, c);
    a = as_int(a);
    b = as_int(b);
    if (a.k > O_SNG || b.k > O_SNG) {
        a = checked(as_double(a));
        b = checked(as_double(b));
    } else if (a.k == O_SNG || b.k == O_SNG) {
        a = checked(as_float(a));
        b = checked(as_float(b));
    }
    return opd(O_BOOL, "(%s%s%s)", a.s, c, b.s);
}

static Opd logical(int op, Opd a, Opd b)
{
    if (a.k == O_BOOL && b.k == O_BOOL) {
        if (strlen(a.s) + strlen(b.s) > 160)
            a = settle(a);
        if (strlen(a.s) + strlen(b.s) > 160)
            b = settle(b);
        switch (op) {
        case K_AND: return opd(O_BOOL, "(%s&&%s)", a.s, b.s);
        case K_OR: return opd(O_BOOL, "(%s||%s)", a.s, b.s);
        case K_XOR: return opd(O_BOOL, "(%s!=%s)", a.s, b.s);
        case K_EQV: return opd(O_BOOL, "(%s==%s)", a.s, b.s);
        case K_IMP: return opd(O_BOOL, "(!%s||%s)", a.s, b.s);
        }
    }
    a = as_int16(a);
    b = as_int16(b);
    const char *f = op == K_AND ? "%s&%s" : op == K_OR ? "%s|%s" : op == K_XOR ? "%s^%s" : op == K_EQV ? "~(%s^%s)" : "~%s|%s";
    double lo = -32768, hi = 32767;
    if (op == K_AND && (a.lo >= 0 || b.lo >= 0)) {
        lo = 0;
        hi = a.lo >= 0 && b.lo >= 0 ? fmin(a.hi, b.hi) : a.lo >= 0 ? a.hi : b.hi;
    }
    return settle(integer(lo, hi, f, a.s, b.s));
}

static Opd divide_int(int op, Opd a, Opd b)     // \ と MOD
{
    a = settle(as_int16(a));
    b = as_int16(b);
    if (!b.nonzero) {
        b = settle(b);
        out("if(!%s)" BAD, b.s, cur_id);
    }
    if (op == K_MOD) {
        double m = fmax(fabs(b.lo), fabs(b.hi)) - 1;
        return settle(integer(a.lo >= 0 ? 0 : -m, m, "%s%%%s", a.s, b.s));
    }
    return settle(integer(a.lo >= 0 && b.lo >= 0 ? 0 : -32768, 32768, "%s/%s", a.s, b.s));
}

static Opd arith(int op, Opd a, Opd b)
{
    if (op == '\\' || op == K_MOD)
        return divide_int(op, a, b);
    a = as_int(a);
    b = as_int(b);
    if (a.k == O_VAL || b.k == O_VAL)
        cannot();
    if (a.k == O_INT && b.k == O_INT && op != '/' && op != '^') {
        double v[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi}, lo = v[0], hi = v[0];
        for (int i = 1; i < 4; i++)
            lo = fmin(lo, v[i]), hi = fmax(hi, v[i]);
        if (op != '*') {
            lo = op == '+' ? a.lo + b.lo : a.lo - b.hi;
            hi = op == '+' ? a.hi + b.hi : a.hi - b.lo;
        }
        if (lo >= -EXACT && hi <= EXACT)
            return settle(integer(lo, hi, "%s%c%s", a.s, op, b.s));
    }
    bool dbl = a.k == O_DBL || b.k == O_DBL;
    if (op == '^') {
        if (!dbl && b.k == O_INT && b.lo == 2 && b.hi == 2) {
            a = as_float(a);
            b = a;
            op = '*';
        } else {
            a = settle(checked(as_double(a)));
            b = settle(checked(as_double(b)));
            out("if(%s==0&&%s<0)" BAD, a.s, b.s, cur_id);
            Opd r = settle(opd(O_DBL, "pow(%s,%s)", a.s, b.s));
            r.raw = true;
            if (!dbl) {
                r = settle(opd(O_SNG, "(float)%s", r.s));
                r.raw = true;
            }
            return r;
        }
    }
    a = dbl ? as_double(a) : as_float(a);
    b = dbl ? as_double(b) : as_float(b);
    if (op == '/') {
        b = checked(b);
        if (!b.nonzero)
            out("if(%s==0)" BAD, b.s, cur_id);
    }
    Opd r = settle(opd(dbl ? O_DBL : O_SNG, "%s%c%s", a.s, op, b.s));
    r.raw = true;
    return r;
}

static Opd parse(int min)
{
    Opd a = primary();
    for (;;) {
        int op = cp->op, p = op_prec[op];
        if (!p || p < min)
            return a;
        cp++;
        Opd b = parse(p + 1);
        if ((a.k == O_STR) != (b.k == O_STR))
            cannot();
        if (p == OP_REL) {
            a = compare(op, a, b);
        } else if (a.k == O_STR) {
            if (op != '+')
                cannot();
            need_runtime();
            made_string = true;
            a = settle(opd(O_STR, "rt_cat(%s,%s)", a.s, b.s));
        } else {
            a = p <= OP_AND ? logical(op, a, b) : arith(op, a, b);
        }
    }
}

Opd c_expr(void) { return parse(0); }

Opd c_expr_num(void)
{
    Opd o = parse(0);
    if (o.k == O_STR)
        cannot();
    return o;
}
