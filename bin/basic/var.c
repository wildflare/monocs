// 変数と配列
#include "basic.h"

#define HASH 256
static Name *names[HASH];
uint8_t deftype[26] = {[0 ... 25] = VT_SNG};
static int option_base;

Name *find_name(const char *s, int len)
{
    unsigned h = 0;
    for (int i = 0; i < len; i++)
        h = h * 31 + (unsigned char)s[i];
    Name **pp = &names[h % HASH];
    for (; *pp; pp = &(*pp)->next)
        if (!strncmp((*pp)->s, s, len) && !(*pp)->s[len])
            return *pp;
    Name *n = calloc(1, sizeof(Name) + len + 1);
    memcpy(n->s, s, len);
    return *pp = n;
}

void erase_array(Name *n, int type)
{
    Array *a = n->arr[type];
    if (!a)
        return;
    if (type == VT_STR)
        for (int i = 0; i < a->total; i++)
            str_later(a->s[i]);
    free(a->d);
    free(a);
    n->arr[type] = NULL;
}

// 名前そのものは残す（字句が指しているため）
void clear_vars(void)
{
    for (int h = 0; h < HASH; h++) {
        for (Name *n = names[h]; n; n = n->next) {
            str_later(n->v[VT_STR].s);
            n->v[VT_STR].s = NULL;
            for (int t = 0; t < 4; t++) {
                if (t != VT_STR)
                    n->v[t].d = 0;
                erase_array(n, t);
                free(n->fn[t]);
                n->fn[t] = NULL;
            }
        }
    }
    memset(deftype, VT_SNG, sizeof(deftype));
    option_base = 0;
}

void set_deftype(int from, int to, int type)
{
    for (int c = from; c <= to; c++)
        deftype[c - 'A'] = type;
}

void set_option_base(int base) { option_base = base; }

void dim_array(Name *n, int type, int nd, const int *upper)
{
    if (n->arr[type])
        err(E_DUPLICATE);
    Array a = {.nd = nd, .total = 1};
    for (int i = 0; i < nd; i++) {
        a.dim[i] = upper[i] - option_base + 1;
        if (a.dim[i] <= 0)
            err(E_SUBSCRIPT);
        if (a.total > (64 << 20) / a.dim[i])        // 要素は 6,400 万個まで
            err(E_MEMORY);
        a.total *= a.dim[i];
    }
    a.d = calloc(a.total, sizeof(double));
    Array *p = a.d ? malloc(sizeof(Array)) : NULL;
    if (!p) {
        free(a.d);
        err(E_MEMORY);
    }
    *p = a;
    n->arr[type] = p;
}

// 変数か、配列の要素。DIM していない配列は、上端 10 で作る
Ref parse_ref(void)
{
    if (ip->op != T_VAR)
        err(E_SYNTAX);
    Name *n = ip->n;
    int type = var_type(n, ip->type);
    ip++;
    if (ip->op != '(')
        return type == VT_STR ? (Ref){.type = type, .s = &n->v[type].s} : (Ref){.type = type, .d = &n->v[type].d};
    ip++;
    int sub[8], nd = 0;
    do {
        if (nd == 8)
            err(E_SUBSCRIPT);
        sub[nd++] = expr_int();
    } while (accept(','));
    expect(')');
    Array *a = n->arr[type];
    if (!a) {
        dim_array(n, type, nd, (int[8]){10, 10, 10, 10, 10, 10, 10, 10});
        a = n->arr[type];
    }
    if (a->nd != nd)
        err(E_SUBSCRIPT);
    int at = 0;
    for (int i = 0; i < nd; i++) {
        int k = sub[i] - option_base;
        if (k < 0 || k >= a->dim[i])
            err(E_SUBSCRIPT);
        at = at * a->dim[i] + k;
    }
    return type == VT_STR ? (Ref){.type = type, .s = &a->s[at]} : (Ref){.type = type, .d = &a->d[at]};
}

void store(Ref r, Value v)
{
    if ((r.type == VT_STR) != (v.type == VT_STR))
        err(E_TYPE);
    if (r.type == VT_STR) {
        v.s->refs++;
        str_later(*r.s);
        *r.s = v.s;
    } else {
        *r.d = v.type <= r.type ? v.d : fit(r.type, v.d);       // 広い型へはそのまま入る
    }
}
