// POSIX の正規表現（regcomp・regexec・regerror・regfree。2026-12-22）。picolibc のものの代わり（picolibc より先に
// リンクされる。regex.h はそのまま）。picolibc のものは 1 バイトずつ見る（. が日本語の 1 文字に合わない）、拡張形の
// 後方参照がない、`a|` を誤りにする、`[` で落ちる、GNU の書き方（\| \w \< \b）がない。
//
// 動きは glibc（C.UTF-8）に合わせる: いちばん左の、いちばん長い一致。文字は UTF-8（ロケールは見ない。正しくない
// バイトは . と [^...] に合わない）。GNU の拡張: \w \W \s \S \< \> \b \B \` \'、基本形の \| \+ \?、拡張形の \1〜\9。
//
// しくみ:
//   1. パターンを木（Node）に読み（regparse.c）、短い命令の並び（Inst）にする（emit）
//   2. 後方参照がなければ、文字を 1 つずつ進めながら「いられる命令」をすべて同時に追う（regexec.c の run_nfa。時間は文字の数 ×
//      命令の数まで。パターンしだいで急に遅くなることがない）。同じ命令に 2 つの道から着いたら、よいほう（始まりが
//      左、いちばん長い、かっこの中は better）だけを残す
//   3. 後方参照があれば、道を 1 つずつ試す（run_backtrack。時間の上限を超えたら REG_ESPACE）
//   4. 一致が始まりうる最初のバイトの表（first）か、必ず始まる文字列（prefix）で、合わないところを飛ばす
#include "regex_int.h"

#define MAX_INST    40000           // 命令の数の上限（{n,m} の開いた後。超えたら REG_ESPACE）

// ---- 木 → 命令 ----

static int emit1(struct re_guts *g, int op, int32_t x, int32_t y)
{
    if (g->n == g->cap) {
        int cap = g->cap ? g->cap * 2 : 32;
        Inst *in = g->n < MAX_INST ? realloc(g->in, sizeof *in * (size_t)cap) : nullptr;
        if (!in)
            return -1;
        g->in = in;
        g->cap = cap;
    }
    g->in[g->n] = (Inst){op, x, y};
    return g->n++;
}

static bool emit(struct re_guts *g, const Node *n);

static bool emit_alt(struct re_guts *g, const Node *n)
{
    int out = -1;               // 終わりへ飛ぶ JMP の並び（x でつないでおく）
    for (const Node *c = n->child; c; c = c->next) {
        int split = c->next ? emit1(g, I_SPLIT, 0, 0) : 0;
        if (split < 0 || !emit(g, c))
            return false;
        if (!c->next)
            break;
        int j = emit1(g, I_JMP, out, 0);
        if (j < 0)
            return false;
        out = j;
        g->in[split].x = split + 1;
        g->in[split].y = g->n;
    }
    while (out >= 0) {
        int next = g->in[out].x;
        g->in[out].x = g->n;
        out = next;
    }
    return true;
}

static bool emit_repeat_body(struct re_guts *g, const Node *n)
{
    int copies = n->max < 0 && n->min > 0 ? n->min - 1 : n->min;    // x+ は x のすぐ後で戻る（写しを増やさない）
    for (int i = 0; i < copies; i++)
        if (!emit(g, n->child))
            return false;
    if (n->max < 0) {
        // L: [SPLIT 中, 外] / MARK / 中 / LOOP → MARK か次（SPLIT は 0 回でもよいときだけ）
        int l = g->n, m = g->nmarks++, mark = l + (n->min == 0);
        if ((n->min == 0 && emit1(g, I_SPLIT, mark, 0) < 0) || emit1(g, I_MARK, m, 0) < 0 || !emit(g, n->child) ||
            emit1(g, I_LOOP, m, mark) < 0)
            return false;
        if (n->min == 0)
            g->in[l].y = g->n;
        return true;
    }
    int out = -1;
    for (int i = n->min; i < n->max; i++) {
        int s = emit1(g, I_SPLIT, 0, out);
        if (s < 0 || !emit(g, n->child))
            return false;
        g->in[s].x = s + 1;
        out = s;
    }
    while (out >= 0) {
        int next = g->in[out].y;
        g->in[out].y = g->n;
        out = next;
    }
    return true;
}

static bool emit_repeat(struct re_guts *g, const Node *n)
{
    int more = n->max < 0 || n->max > 1;
    g->loops += more;
    bool ok = emit_repeat_body(g, n);
    g->loops -= more;
    return ok;
}

static bool emit(struct re_guts *g, const Node *n)
{
    switch (n->kind) {
    case N_INST:
        return emit1(g, n->in.op, n->in.op == I_CHAR && (g->flags & REG_ICASE) ? re_fold(n->in.x) : n->in.x, 0) >= 0;
    case N_GROUP:
        g->looped[n->group] = g->loops > 0;
        return emit1(g, I_SAVE, n->group * 2, 0) >= 0 && emit(g, n->child) && emit1(g, I_SAVE, n->group * 2 + 1, 0) >= 0;
    case N_CAT:
        for (const Node *c = n->child; c; c = c->next)
            if (!emit(g, c))
                return false;
        return true;
    case N_ALT:
        return emit_alt(g, n);
    case N_REPEAT:
        return emit_repeat(g, n);
    }
    return true;
}

// ---- 最初のバイト ----

static void first_add(struct re_guts *g, int32_t c)
{
    unsigned b = c < 0x80 ? (unsigned)c : c >= BAD_BYTE ? (unsigned)(c - BAD_BYTE)
               : c < 0x800 ? 0xC0u | (unsigned)c >> 6 : c < 0x10000 ? 0xE0u | (unsigned)c >> 12 : 0xF0u | (unsigned)c >> 18;
    g->first[b >> 5] |= 1u << (b & 31);
}

// 始めから文字を読むまでの道をすべてたどり、最初のバイトになりうるものを集める
static bool find_first(struct re_guts *g)
{
    int *stack = malloc(sizeof *stack * (size_t)(g->n * 2 + 2));
    char *seen = calloc(1, (size_t)g->n);
    if (!stack || !seen) {
        free(stack);
        free(seen);
        return false;
    }
    int sp = 0, count = 0;
    g->skip = true;
    stack[sp++] = 0;
    while (sp > 0) {
        int pc = stack[--sp];
        if (seen[pc])
            continue;
        seen[pc] = 1;
        const Inst *i = &g->in[pc];
        switch (i->op) {
        case I_CHAR:
            first_add(g, i->x);
            if (g->flags & REG_ICASE) {
                first_add(g, i->x < 0x80 ? toupper((int)i->x) : i->x);
                if (i->x >= 0x80 || i->x == 's' || i->x == 'k')     // 小文字にすると ASCII になる文字（ſ・K）も
                    for (unsigned b = 0xC2; b < 0xF5; b++)
                        g->first[b >> 5] |= 1u << (b & 31);
            }
            break;
        case I_SET:
            for (int k = 0; k < 4; k++)
                g->first[k] |= g->sets[i->x].ascii[k];
            for (int k = 4; k < 8; k++)
                g->first[k] = ~0u;
            break;
        case I_ANY: case I_BACKREF:
            memset(g->first, 0xFF, sizeof g->first);
            if (i->op == I_BACKREF)
                g->skip = false;
            break;
        case I_MATCH:
            g->skip = false;
            break;
        case I_SPLIT:
            stack[sp++] = i->y;
            stack[sp++] = i->x;
            break;
        case I_JMP:
            stack[sp++] = i->x;
            break;
        case I_LOOP:
            stack[sp++] = i->y;
            stack[sp++] = pc + 1;
            break;
        default:
            stack[sp++] = pc + 1;
        }
    }
    free(stack);
    free(seen);
    g->only = -1;
    for (int b = 0; b < 256; b++)
        if (g->first[b >> 5] >> (b & 31) & 1) {
            count++;
            g->only = b;
        }
    if (count != 1)
        g->only = -1;
    int pc = 0;
    while (g->in[pc].op == I_SAVE)
        pc++;
    g->anchored = g->in[pc].op == I_ASSERT && g->in[pc].x == A_BOL && !(g->flags & REG_NEWLINE);
    return true;
}

// 文字を読まない命令を先にたどっておく（かっこの場所を覚えないときに使う）
static bool find_follow(struct re_guts *g)
{
    size_t n = (size_t)g->n, room = n * 4 + 64, used = 0;
    int *stack = malloc(sizeof *stack * (n * 2 + 2)), *seen = calloc(n, sizeof *seen);
    g->follow = malloc(sizeof *g->follow * room);
    g->follow_at = malloc(sizeof *g->follow_at * n);
    bool ok = stack && seen && g->follow && g->follow_at;
    for (int from = 0; ok && from < g->n; from++) {
        g->follow_at[from] = -1;
        int before = from ? g->in[from - 1].op : I_CHAR;
        if (before != I_CHAR && before != I_ANY && before != I_SET)
            continue;                   // 使うのは、始めと、文字を読んだ後だけ
        size_t at = used;
        int sp = 0;
        bool simple = true;
        stack[sp++] = from;
        while (sp > 0 && simple) {
            int pc = stack[--sp];
            if (seen[pc] == from + 1)
                continue;
            seen[pc] = from + 1;
            const Inst *i = &g->in[pc];
            switch (i->op) {
            case I_JMP:
                stack[sp++] = i->x;
                break;
            case I_SPLIT:               // add と同じ順に（x が先）
                stack[sp++] = i->y;
                stack[sp++] = i->x;
                break;
            case I_LOOP:
                stack[sp++] = pc + 1;
                stack[sp++] = i->y;
                break;
            case I_SAVE: case I_MARK:
                stack[sp++] = pc + 1;
                break;
            case I_ASSERT:
                simple = false;
                break;
            default:
                simple = used + 2 <= room;
                if (simple)
                    g->follow[used++] = pc;
            }
        }
        if (simple && used < room) {
            g->follow[used++] = -1;
            g->follow_at[from] = (int)at;
        } else {
            used = at;
        }
    }
    free(stack);
    free(seen);
    int pc = 0;
    while (g->in[pc].op == I_SAVE)
        pc++;
    g->dots = g->n > pc + 3 && g->in[pc].op == I_SPLIT && g->in[pc].y == pc + 4 && g->in[pc + 1].op == I_MARK && g->in[pc + 2].op == I_ANY &&
              g->in[pc + 3].op == I_LOOP ? pc + 2 : -1;
    return ok;
}

static int encode(int32_t c, char *p)
{
    if (c < 0x80)
        return p[0] = (char)c, 1;
    int n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, c >>= 6)
        p[i] = (char)(0x80 | (c & 0x3F));
    p[0] = (char)((0xF00 >> n & 0xFF) | c);
    return n;
}

static bool find_prefix(struct re_guts *g)
{
    int n = 0;
    while (g->in[n].op == I_CHAR && re_valid(g->in[n].x))
        n++;
    if (n < 2 || (g->flags & REG_ICASE))
        return true;
    if (!(g->prefix = malloc((size_t)n * 4)))
        return false;
    for (int i = 0; i < n; i++)
        g->nprefix += (size_t)encode(g->in[i].x, g->prefix + g->nprefix);
    g->literal = g->in[n].op == I_MATCH;
    return true;
}

// ---- regcomp ----

static void guts_free(struct re_guts *g)
{
    if (!g)
        return;
    for (int i = 0; i < g->nsets; i++)
        free(g->sets[i].r);
    free(g->sets);
    free(g->looped);
    free(g->prefix);
    free(g->follow);
    free(g->follow_at);
    free(g->in);
    free(g);
}

int regcomp(regex_t *restrict re, const char *restrict pattern, int flags)
{
    struct re_guts *g = calloc(1, sizeof *g);
    re->re_magic = 0;
    re->re_g = nullptr;
    re->re_nsub = 0;
    if (!g)
        return REG_ESPACE;
    g->flags = flags;
    Parser P = {.p = pattern, .end = flags & REG_PEND ? re->re_endp : pattern + strlen(pattern),
                .ere = (flags & REG_EXTENDED) != 0, .g = g};
    Node *tree = flags & REG_NOSPEC ? re_parse_literal(&P) : re_parse(&P);
    if (tree) {
        g->looped = calloc((size_t)g->nsub + 1, sizeof *g->looped);
        if (!g->looped || !emit(g, tree) || emit1(g, I_MATCH, 0, 0) < 0)
            P.err = REG_ESPACE;
    }
    for (Node *n = P.nodes, *next; n; n = next) {
        next = n->all;
        free(n);
    }
    if (!P.err && (!find_first(g) || !find_prefix(g) || !find_follow(g)))
        P.err = REG_ESPACE;
    if (P.err) {
        guts_free(g);
        return P.err;
    }
    re->re_nsub = (size_t)g->nsub;
    re->re_g = g;
    re->re_magic = MAGIC;
    return 0;
}

void regfree(regex_t *re)
{
    if (re->re_magic != MAGIC)
        return;
    guts_free(re->re_g);
    re->re_g = nullptr;
    re->re_magic = 0;
}

// ---- regerror ----（文は glibc と同じ）

size_t regerror(int code, const regex_t *restrict re, char *restrict buf, size_t size)
{
    (void)re;
    static const char *const text[] = {
        [0] = "Success",
        [REG_NOMATCH] = "No match",
        [REG_BADPAT] = "Invalid regular expression",
        [REG_ECOLLATE] = "Invalid collation character",
        [REG_ECTYPE] = "Invalid character class name",
        [REG_EESCAPE] = "Trailing backslash",
        [REG_ESUBREG] = "Invalid back reference",
        [REG_EBRACK] = "Unmatched [, [^, [:, [., or [=",
        [REG_EPAREN] = "Unmatched ( or \\(",
        [REG_EBRACE] = "Unmatched \\{",
        [REG_BADBR] = "Invalid content of \\{\\}",
        [REG_ERANGE] = "Invalid range end",
        [REG_ESPACE] = "Memory exhausted",
        [REG_BADRPT] = "Invalid preceding regular expression",
    };
    const char *s = code >= 0 && code < (int)(sizeof text / sizeof text[0]) && text[code] ? text[code] : "Unknown error";
    size_t n = strlen(s) + 1;
    if (size > 0) {
        size_t k = n < size ? n : size;
        memcpy(buf, s, k);
        buf[k - 1] = '\0';
    }
    return n;
}
