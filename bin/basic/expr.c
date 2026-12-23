// 式。演算の強さは、強い順に ^、負の符号、* /、\、MOD、+ -、比べる、NOT、AND、OR、XOR、EQV、IMP
#include "basic.h"
#include <math.h>

enum { P_IMP = 1, P_EQV, P_XOR, P_OR, P_AND, P_NOT, P_REL, P_ADD, P_MOD, P_IDIV, P_MUL, P_NEG, P_POW };

static const uint8_t prec[T_LAST] = {
    ['^'] = P_POW, ['*'] = P_MUL, ['/'] = P_MUL, ['\\'] = P_IDIV, [K_MOD] = P_MOD, ['+'] = P_ADD, ['-'] = P_ADD,
    ['='] = P_REL, ['<'] = P_REL, ['>'] = P_REL, [T_LE] = P_REL, [T_GE] = P_REL, [T_NE] = P_REL,
    [K_AND] = P_AND, [K_OR] = P_OR, [K_XOR] = P_XOR, [K_EQV] = P_EQV, [K_IMP] = P_IMP,
};

static Str empty = {.refs = STATIC_REF};

static Value parse(int min);

static Value primary(void)
{
    Tok *t = ip;
    switch (t->op) {
    case T_NUM:
        ip++;
        return num(t->d, t->type);
    case T_STR:
        ip++;
        return str(t->s);
    case T_VAR: {
        if (t[1].op != '(') {           // 配列でない変数の近道
            int type = var_type(t->n, t->type);
            ip++;
            if (type == VT_STR)
                return str(t->n->v[VT_STR].s ? t->n->v[VT_STR].s : &empty);
            return num(t->n->v[type].d, type);
        }
        Ref r = parse_ref();
        return r.type == VT_STR ? str(*r.s ? *r.s : &empty) : num(*r.d, r.type);
    }
    case T_FN:
        ip++;
        return call_fn(t->n, var_type(t->n, t->type));
    case '(': {
        ip++;
        Value v = parse(0);
        expect(')');
        return v;
    }
    case '-': {
        ip++;
        Value v = parse(P_NEG);
        if (v.type == VT_STR)
            err(E_TYPE);
        v.d = -v.d;
        if (v.type == VT_INT && v.d == 32768)
            v.type = VT_SNG;
        return v;
    }
    case '+':
        ip++;
        return parse(P_NEG);
    case K_NOT: {
        ip++;
        Value v = parse(P_NOT);
        if (v.type == VT_STR)
            err(E_TYPE);
        return num(~to_int16(v.d), VT_INT);
    }
    }
    if (t->op >= F_FIRST) {
        ip++;
        return call_builtin(t->op);
    }
    err(at_end() ? E_MISSING : E_SYNTAX);
}

static int str_compare(const Str *a, const Str *b)
{
    int n = a->len < b->len ? a->len : b->len, c = memcmp(a->s, b->s, n);
    return c ? c : a->len - b->len;
}

static Value compare(int op, Value a, Value b)
{
    int c = a.type == VT_STR ? str_compare(a.s, b.s) : a.d < b.d ? -1 : a.d > b.d;
    bool r = false;
    switch (op) {
    case '=': r = c == 0; break;
    case '<': r = c < 0; break;
    case '>': r = c > 0; break;
    case T_LE: r = c <= 0; break;
    case T_GE: r = c >= 0; break;
    case T_NE: r = c != 0; break;
    }
    return num(r ? -1 : 0, VT_INT);
}

static Value logical(int op, double x, double y)
{
    int a = to_int16(x), b = to_int16(y), r = 0;
    switch (op) {
    case K_AND: r = a & b; break;
    case K_OR: r = a | b; break;
    case K_XOR: r = a ^ b; break;
    case K_EQV: r = ~(a ^ b); break;
    case K_IMP: r = ~a | b; break;
    }
    return num(r, VT_INT);
}

static Value arith(int op, Value a, Value b)
{
    int type = a.type > b.type ? a.type : b.type;
    double d;
    switch (op) {
    case '+': d = a.d + b.d; break;
    case '-': d = a.d - b.d; break;
    case '*': d = a.d * b.d; break;
    case '/':
        if (b.d == 0)
            err(E_DIV0);
        d = a.d / b.d;
        type = type == VT_INT ? VT_SNG : type;
        break;
    case '^':
        if (a.d == 0 && b.d < 0)
            err(E_DIV0);
        d = pow(a.d, b.d);
        if (isnan(d))
            err(E_ILLEGAL);
        type = type == VT_INT ? VT_SNG : type;
        break;
    default: {      // \ と MOD は、整数に丸めてから
        int x = to_int16(a.d), y = to_int16(b.d);
        if (!y)
            err(E_DIV0);
        d = op == '\\' ? x / y : x % y;
        type = VT_INT;
    }
    }
    if (type == VT_INT) {
        if (d < -32768 || d > 32767)
            type = VT_SNG;              // 整数どうしの計算があふれたら単精度に
        else
            return num(d, VT_INT);
    }
    return num(fit(type, d), type);
}

static Value parse(int min)
{
    Value a = primary();
    for (;;) {
        int op = ip->op, p = prec[op];
        if (!p || p < min)
            return a;
        ip++;
        Value b = parse(p + 1);
        if ((a.type == VT_STR) != (b.type == VT_STR))
            err(E_TYPE);
        if (p == P_REL) {
            a = compare(op, a, b);
        } else if (a.type == VT_STR) {
            if (op != '+')
                err(E_TYPE);
            Str *s = str_alloc(a.s->len + b.s->len);
            memcpy(s->s, a.s->s, a.s->len);
            memcpy(s->s + a.s->len, b.s->s, b.s->len);
            s->s[s->len] = '\0';
            s->chars = a.s->chars + b.s->chars;
            a = str(s);
        } else {
            a = p <= P_AND ? logical(op, a.d, b.d) : arith(op, a, b);
        }
    }
}

Value expr(void) { return parse(0); }

double expr_num(void)
{
    Value v = parse(0);
    if (v.type == VT_STR)
        err(E_TYPE);
    return v.d;
}

int expr_int(void) { return to_int16(expr_num()); }

int expr_range(int lo, int hi)
{
    double d = floor(expr_num() + 0.5);
    if (!(d >= lo && d <= hi))
        err(E_ILLEGAL);
    return (int)d;
}

Str *expr_str(void)
{
    Value v = parse(0);
    if (v.type != VT_STR)
        err(E_TYPE);
    return v.s;
}
