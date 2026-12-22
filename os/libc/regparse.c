// 正規表現のパターンを木（Node）に読む。しくみは regcomp.c の頭
#include "regex_int.h"

#define MAX_REPEAT  32767           // glibc の RE_DUP_MAX
#define MAX_DEPTH   1000            // ( の入れ子

// ---- [...] ----

static const struct {
    const char *name;
    int (*test)(wint_t);
} classes[] = {
    {"alpha", iswalpha}, {"digit", iswdigit}, {"alnum", iswalnum}, {"upper", iswupper}, {"lower", iswlower},
    {"space", iswspace}, {"blank", iswblank}, {"punct", iswpunct}, {"print", iswprint}, {"graph", iswgraph},
    {"cntrl", iswcntrl}, {"xdigit", iswxdigit},
};
enum { C_ALPHA = 0, C_ALNUM = 2, C_UPPER = 3, C_LOWER = 4, C_SPACE = 5, C_COUNT = sizeof classes / sizeof classes[0] };

static bool set_has_raw(const Set *s, int32_t c)
{
    for (int i = 0; i < s->nr; i++)
        if (c >= s->r[i].lo && c <= s->r[i].hi)
            return true;
    for (int i = 0; s->mask >> i; i++)
        if ((s->mask >> i & 1) && classes[i].test((wint_t)c))
            return true;
    return s->word && c == '_';
}

bool re_set_has(const Set *s, int32_t c, bool icase)
{
    if (c < 0x80)
        return c >= 0 && (s->ascii[c >> 5] >> (c & 31) & 1);
    if (!re_valid(c))
        return false;
    bool in = set_has_raw(s, c) ||
              (icase && (set_has_raw(s, (int32_t)towlower((wint_t)c)) || set_has_raw(s, (int32_t)towupper((wint_t)c))));
    return in != s->neg;
}

static void set_finish(Set *s, int flags)
{
    memset(s->ascii, 0, sizeof s->ascii);
    for (int32_t c = 0; c < 0x80; c++) {
        bool in = set_has_raw(s, c) || ((flags & REG_ICASE) && isalpha((int)c) && set_has_raw(s, c ^ 0x20));
        if (in != s->neg && !(s->neg && c == '\n' && (flags & REG_NEWLINE)))
            s->ascii[c >> 5] |= 1u << (c & 31);
    }
}

// ---- 木 ----

static Node *fail(Parser *P, int err)
{
    if (!P->err)
        P->err = err;
    return nullptr;
}

static Node *node(Parser *P, int kind)
{
    Node *n = calloc(1, sizeof *n);
    if (!n)
        return fail(P, REG_ESPACE);
    n->kind = kind;
    n->all = P->nodes;
    P->nodes = n;
    return n;
}

static Node *inst_node(Parser *P, int op, int32_t x)
{
    Node *n = node(P, N_INST);
    if (n)
        n->in = (Inst){op, x, 0};
    return n;
}

static Set *new_set(Parser *P)
{
    struct re_guts *g = P->g;
    Set *s = realloc(g->sets, sizeof *s * (size_t)(g->nsets + 1));
    if (!s) {
        fail(P, REG_ESPACE);
        return nullptr;
    }
    g->sets = s;
    s += g->nsets++;
    memset(s, 0, sizeof *s);
    return s;
}

static bool add_range(Parser *P, Set *s, int32_t lo, int32_t hi)
{
    if (s->nr == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        Range *r = realloc(s->r, sizeof *r * (size_t)cap);
        if (!r) {
            fail(P, REG_ESPACE);
            return false;
        }
        s->r = r;
        s->cap = cap;
    }
    s->r[s->nr++] = (Range){lo, hi};
    return true;
}

// 種類 mask（\w なら word も）の 1 文字
static Node *class_node(Parser *P, unsigned mask, bool word, bool neg)
{
    Set *s = new_set(P);
    if (!s)
        return nullptr;
    s->mask = mask;
    s->word = word;
    s->neg = neg;
    set_finish(s, P->g->flags & ~REG_NEWLINE);
    return inst_node(P, I_SET, P->g->nsets - 1);
}

static int32_t next_char(Parser *P)
{
    int len;
    int32_t c = re_decode(P->p, P->end, &len);
    P->p += len;
    return c;
}

// [ の中の [.x.]・[=x=]・ふつうの 1 文字。[:名前:] なら NO_CHAR で、種類を s に足す
static int32_t bracket_item(Parser *P, Set *s)
{
    char k = P->end - P->p >= 2 && P->p[0] == '[' ? P->p[1] : 0;
    if (k != ':' && k != '.' && k != '=')
        return next_char(P);
    const char *name = P->p + 2, *q = name;
    while (q + 1 < P->end && !(q[0] == k && q[1] == ']'))
        q++;
    if (q + 1 >= P->end) {
        fail(P, REG_EBRACK);
        return NO_CHAR;
    }
    size_t n = (size_t)(q - name);
    P->p = q + 2;
    if (k == ':') {
        for (int i = 0; i < C_COUNT; i++)
            if (strlen(classes[i].name) == n && !memcmp(classes[i].name, name, n)) {
                if ((P->g->flags & REG_ICASE) && (i == C_UPPER || i == C_LOWER))
                    i = C_ALPHA;
                s->mask |= 1u << i;
                return NO_CHAR;
            }
        fail(P, REG_ECTYPE);
        return NO_CHAR;
    }
    int len = 0;
    int32_t c = n ? re_decode(name, q, &len) : 0;
    if (n == 0 || (size_t)len != n) {
        fail(P, REG_ECOLLATE);
        return NO_CHAR;
    }
    return c;
}

// [ の次から ] まで
static Node *parse_bracket(Parser *P)
{
    Set *s = new_set(P);
    if (!s)
        return nullptr;
    if (P->p < P->end && *P->p == '^') {
        s->neg = true;
        P->p++;
    }
    for (bool start = true;; start = false) {
        if (P->p >= P->end)
            return fail(P, REG_EBRACK);
        if (*P->p == ']' && !start) {
            P->p++;
            break;
        }
        bool dash = *P->p == '-';
        // 途中の - は、範囲の始めにはなれない（[a-c-e]。始めか終わりなら文字）
        if (dash && !start && P->end - P->p >= 2 && P->p[1] != ']' && !(P->end - P->p >= 3 && P->p[1] == '-' && P->p[2] != ']'))
            return fail(P, REG_ERANGE);
        int32_t lo = bracket_item(P, s);
        if (P->err)
            return nullptr;
        bool range = P->end - P->p >= 2 && P->p[0] == '-' && P->p[1] != ']';
        if (lo == NO_CHAR) {
            if (range)
                return fail(P, REG_ERANGE);     // [[:alpha:]-z]
            continue;
        }
        int32_t hi = lo;
        if (range) {
            P->p++;
            unsigned mask = s->mask;
            hi = bracket_item(P, s);
            if (P->err)
                return nullptr;
            if (hi == NO_CHAR || s->mask != mask || hi < lo)
                return fail(P, REG_ERANGE);
        } else if (P->end - P->p == 1 && P->p[0] == '-') {
            return fail(P, REG_EBRACK);
        }
        if (!add_range(P, s, lo, hi))
            return nullptr;
    }
    set_finish(s, P->g->flags);
    return inst_node(P, I_SET, P->g->nsets - 1);
}

// 続くものが、基本形なら \X、拡張形なら X か
static bool at_op(const Parser *P, char x)
{
    if (P->ere)
        return P->p < P->end && *P->p == x;
    return P->end - P->p >= 2 && P->p[0] == '\\' && P->p[1] == x;
}

static void skip_op(Parser *P)
{
    P->p += P->ere ? 1 : 2;
}

static Node *parse_group(Parser *P)
{
    int k = ++P->g->nsub;
    if (++P->depth > MAX_DEPTH)
        return fail(P, REG_ESPACE);
    Node *n = node(P, N_GROUP), *body = n ? re_parse(P) : nullptr;
    if (!body)
        return nullptr;
    if (!at_op(P, ')'))
        return fail(P, REG_EPAREN);
    skip_op(P);
    P->depth--;
    n->group = k;
    n->child = body;
    if (k <= 9)
        P->closed |= 1u << k;
    return n;
}

// \ の次の 1 文字。*anchor は、繰り返しを付けられないもの
static Node *parse_escape(Parser *P, bool *anchor)
{
    static const char asserts[] = "<>bB`'";
    static const int8_t kinds[] = {A_BOW, A_EOW, A_WORDB, A_NWORDB, A_BUF_START, A_BUF_END};
    if (P->p >= P->end)
        return fail(P, REG_EESCAPE);
    char c = *P->p;
    const char *a = c ? strchr(asserts, c) : nullptr;
    if (a) {
        P->p++;
        *anchor = true;
        return inst_node(P, I_ASSERT, kinds[a - asserts]);
    }
    if (c >= '1' && c <= '9') {
        P->p++;
        if (!(P->closed >> (c - '0') & 1))
            return fail(P, REG_ESUBREG);
        P->g->backref = true;
        return inst_node(P, I_BACKREF, c - '0');
    }
    if (c == 'w' || c == 'W' || c == 's' || c == 'S') {
        P->p++;
        bool word = c == 'w' || c == 'W';
        return class_node(P, 1u << (word ? C_ALNUM : C_SPACE), word, c == 'W' || c == 'S');
    }
    return inst_node(P, I_CHAR, next_char(P));
}

// {n}・{n,}・{,m}・{n,m} の { の次から
static bool parse_interval(Parser *P, int *min, int *max)
{
    int v[2] = {-1, -1}, i = 0;
    for (; P->p < P->end; P->p++) {
        if (*P->p >= '0' && *P->p <= '9') {
            v[i] = (v[i] < 0 ? 0 : v[i]) * 10 + (*P->p - '0');
            if (v[i] > MAX_REPEAT)
                v[i] = MAX_REPEAT + 1;
        } else if (*P->p == ',' && i == 0) {
            i = 1;
        } else {
            break;
        }
    }
    if (!at_op(P, '}') || (v[0] < 0 && i == 0)) {
        while (P->p < P->end && !at_op(P, '}'))
            P->p++;
        fail(P, P->p < P->end ? REG_BADBR : REG_EBRACE);    // } があるかで分ける（glibc と同じ）
        return false;
    }
    skip_op(P);
    *min = v[0] < 0 ? 0 : v[0];
    *max = i == 0 ? *min : v[1];
    if (*max >= 0 && *min > *max)
        fail(P, REG_BADBR);
    else if (*min > MAX_REPEAT || *max > MAX_REPEAT)
        fail(P, REG_ESPACE);
    return !P->err;
}

// 拡張形の {: 回数の形（{n}・{n,}・{,m}・{n,m}）でなければ、文字の {（GNU の grep -E と同じ）
static bool is_interval(const Parser *P)
{
    if (!at_op(P, '{'))
        return false;
    if (!P->ere)
        return true;
    const char *q = P->p + 1, *start = q;
    while (q < P->end && *q >= '0' && *q <= '9')
        q++;
    bool digits = q > start, comma = q < P->end && *q == ',';
    if (comma)
        for (q++; q < P->end && *q >= '0' && *q <= '9'; q++)
            ;
    return q < P->end && *q == '}' && (digits || comma);
}

// 後ろに付いた * + ? {…} を、付いているだけ
static Node *parse_repeats(Parser *P, Node *n)
{
    while (n && P->p < P->end) {
        int min, max;
        if (*P->p == '*') {
            P->p++;
            min = 0, max = -1;
        } else if (at_op(P, '+')) {
            skip_op(P);
            min = 1, max = -1;
        } else if (at_op(P, '?')) {
            skip_op(P);
            min = 0, max = 1;
        } else if (is_interval(P)) {
            skip_op(P);
            if (!parse_interval(P, &min, &max))
                return nullptr;
        } else {
            break;
        }
        Node *r = node(P, N_REPEAT);
        if (!r)
            return nullptr;
        r->child = n;
        r->min = min;
        r->max = max;
        n = r;
    }
    return n;
}

// 1 つの要素（と繰り返し）。start は、パターン・( ・| のすぐ後か（基本形の ^ と * の意味が変わる）
static Node *parse_atom(Parser *P, bool start, bool *anchor)
{
    char c = *P->p;
    bool ere = P->ere;
    *anchor = false;
    if (c == '*' || at_op(P, '+') || at_op(P, '?') || (!ere && at_op(P, '{'))) {
        // 前に何もない繰り返し: 拡張形では読み飛ばす（GNU の grep -E・sed -E と同じ。glibc の regcomp は誤りにする）。
        // 基本形は \{ だけ誤りで、ほかは文字
        if (ere) {
            P->p++;
            return node(P, N_EMPTY);
        }
        if (at_op(P, '{'))
            return fail(P, REG_BADRPT);
        P->p += c == '*' ? 0 : 1;
        return parse_repeats(P, inst_node(P, I_CHAR, next_char(P)));
    }
    if (at_op(P, '(')) {
        skip_op(P);
        return parse_repeats(P, parse_group(P));
    }
    Node *n;
    P->p++;
    if (c == '\\') {
        n = parse_escape(P, anchor);
    } else if (c == '[') {
        n = parse_bracket(P);
    } else if (c == '.') {
        n = inst_node(P, I_ANY, 0);
    } else if (c == '^' && (ere || start)) {
        *anchor = true;
        n = inst_node(P, I_ASSERT, A_BOL);
    } else if (c == '$' && (ere || P->p == P->end || at_op(P, ')') || at_op(P, '|'))) {
        *anchor = true;
        n = inst_node(P, I_ASSERT, A_EOL);
    } else {
        P->p--;
        n = inst_node(P, I_CHAR, next_char(P));
    }
    return *anchor ? n : parse_repeats(P, n);
}

static Node *parse_cat(Parser *P)
{
    Node *cat = node(P, N_CAT);
    if (!cat)
        return nullptr;
    Node **tail = &cat->child;
    bool start = true;
    while (P->p < P->end && !at_op(P, '|')) {
        if (at_op(P, ')')) {
            if (P->depth > 0)
                break;
            if (!P->ere)
                return fail(P, REG_EPAREN);
            // 拡張形の、相手のない ) は文字
        }
        bool anchor;
        Node *n = parse_atom(P, start, &anchor);
        if (!n)
            return nullptr;
        *tail = n;
        tail = &n->next;
        start = false;
    }
    return cat;
}

Node *re_parse(Parser *P)
{
    // ほかの選択肢の中の ( は、後方参照できない（(a)|\\1 は誤り。glibc と同じ）
    unsigned before = P->closed, all;
    Node *first = parse_cat(P);
    all = P->closed;
    if (!first || !at_op(P, '|'))
        return first;
    Node *alt = node(P, N_ALT);
    if (!alt)
        return nullptr;
    alt->child = first;
    Node **tail = &first->next;
    while (at_op(P, '|')) {
        skip_op(P);
        P->closed = before;
        Node *n = parse_cat(P);
        if (!n)
            return nullptr;
        all |= P->closed;
        *tail = n;
        tail = &n->next;
    }
    P->closed = all;
    return alt;
}

Node *re_parse_literal(Parser *P)
{
    Node *cat = node(P, N_CAT), **tail = cat ? &cat->child : nullptr;
    while (!P->err && P->p < P->end) {
        Node *n = inst_node(P, I_CHAR, next_char(P));
        if (n) {
            *tail = n;
            tail = &n->next;
        }
    }
    return P->err ? nullptr : cat;
}
