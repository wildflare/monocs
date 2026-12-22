// 正規表現を文字列に当てる（regexec）。しくみは regcomp.c の頭
#define _GNU_SOURCE         // memmem
#include "regex_int.h"

#define MAX_STEPS   20000000        // run_backtrack の 1 回の上限

// ---- regexec ----

typedef struct {
    const struct re_guts *g;
    const char *str, *begin, *end;  // str は 0 の位置、探すのは begin から
    int eflags;
    int nslots;                     // 覚える場所の数（0 = 合うかだけ、2 = 全体、ほか = かっこも）
    int32_t *best;                  // 見つかったもの（nslots 個）
    bool found;
    // run_nfa: いられる命令の並び（今と次）
    struct List {
        int n;
        int *pcs, *where;           // where[pc] は pcs の中の番号（pcs[where[pc]] == pc のときだけ正しい）
        int neat, *eat;             // pcs の番号のうち、文字を読む命令と I_MATCH のもの
        int32_t *slots;             // 番号ごとに nslots 個
    } lists[2];
    int32_t *work;                  // add の途中の場所
    int32_t before, after;          // 今の位置の前と後の文字（assert 用）
} Exec;

static int32_t char_before(const Exec *x, const char *p)
{
    if (p == x->str)
        return NO_CHAR;
    const char *q = p - 1;
    while (q > x->str && p - q < 4 && ((unsigned char)*q & 0xC0) == 0x80)
        q--;
    int len;
    int32_t c = re_decode(q, x->end, &len);
    return q + len == p ? c : BAD_BYTE + (unsigned char)p[-1];
}

static int32_t char_at(const Exec *x, const char *p)
{
    int len;
    return p < x->end ? re_decode(p, x->end, &len) : NO_CHAR;
}

static bool check(const Exec *x, int kind, int32_t before, int32_t after)
{
    bool nl = x->g->flags & REG_NEWLINE;
    bool wb = re_is_word(before), wa = re_is_word(after);
    switch (kind) {
    case A_BOL: return before == NO_CHAR ? !(x->eflags & REG_NOTBOL) : nl && before == '\n';
    case A_EOL: return after == NO_CHAR ? !(x->eflags & REG_NOTEOL) : nl && after == '\n';
    case A_BOW: return !wb && wa;
    case A_EOW: return wb && !wa;
    case A_WORDB: return wb != wa;
    case A_NWORDB: return wb == wa;
    case A_BUF_START: return before == NO_CHAR;
    default: return after == NO_CHAR;
    }
}

static bool eats(const struct re_guts *g, const Inst *i, int32_t c)
{
    switch (i->op) {
    case I_CHAR: return c == i->x || ((g->flags & REG_ICASE) && re_fold(c) == i->x);
    case I_ANY: return re_valid(c) && !(c == '\n' && (g->flags & REG_NEWLINE));
    case I_SET: return re_set_has(&g->sets[i->x], c, g->flags & REG_ICASE);
    }
    return false;
}

// 覚えを写す（ほとんどは 2 つなので、memcpy を呼ばない）
static inline void copy(int32_t *to, const int32_t *from, int n)
{
    for (int i = 0; i < n; i += 2) {
        to[i] = from[i];
        to[i + 1] = from[i + 1];
    }
}

// 同じところに着いた 2 つの道の、新しいほうの覚え a が、先に着いた b よりよいか。道は長く取るほうから試すので
// （.* の後のかっこは、.* がいちばん長いものが先に着く）、ふつうは先のほうを残す。変えるのは:
//   - 全体（番号 0）: 始まりが左、終わりが右
//   - かっこの終わりだけが違う: 長いほう（(a|ab)(c|bcd) と abcd なら ab）
//   - 繰り返しの中のかっこは最後の 1 回しか覚えていないので、比べない（([0-9]{1,3})+ と 12345 なら 45）。ただし、
//     空の 1 回を余計にまわった道よりは、まわらない道
static bool better(const struct re_guts *g, const int32_t *a, const int32_t *b, int n)
{
    for (int i = 0; i < n; i += 2) {
        if (a[i] == b[i] && a[i + 1] == b[i + 1])
            continue;
        if (i > 0 && g->looped[i / 2])
            return b[i] >= 0 && b[i] == b[i + 1] && a[i] >= 0 && a[i] < a[i + 1];
        if (a[i] != b[i])
            return i == 0 && a[i] < b[i];
        return a[i + 1] > b[i + 1];
    }
    return false;
}

// 命令 pc から、文字を読むところまで進んで l に入れる。pos は今の位置、x->work は今の覚え
static void add(Exec *x, struct List *l, int pc, int32_t pos)
{
    const struct re_guts *g = x->g;
    int nslots = x->nslots;
    int32_t *work = x->work;
    for (;;) {
        int k = l->where[pc];
        bool fresh = !((unsigned)k < (unsigned)l->n && l->pcs[k] == pc);
        if (!fresh) {
            if (nslots == 0)
                return;
            const int32_t *s = l->slots + (size_t)k * (size_t)nslots;
            if (nslots == 2 ? work[0] >= s[0] : !better(g, work, s, nslots))
                return;
        } else {
            k = l->n++;
            l->pcs[k] = pc;
            l->where[pc] = k;
        }
        copy(l->slots + (size_t)k * (size_t)nslots, work, nslots);
        const Inst *i = &g->in[pc];
        switch (i->op) {
        case I_JMP:
            pc = i->x;
            break;
        case I_SPLIT:
            add(x, l, i->x, pos);
            pc = i->y;
            break;
        case I_LOOP:
            add(x, l, i->y, pos);
            pc++;
            break;
        case I_SAVE:
            if (i->x < nslots) {
                int32_t old = work[i->x];
                work[i->x] = pos;
                add(x, l, pc + 1, pos);
                work[i->x] = old;
                return;
            }
            pc++;
            break;
        case I_ASSERT:
            if (!check(x, i->x, x->before, x->after))
                return;
            pc++;
            break;
        case I_MARK:
            pc++;
            break;
        default:
            if (fresh)
                l->eat[l->neat++] = k;
            return;
        }
    }
}

// add と同じ。先の並びがわかっていれば、それを使う
static void go(Exec *x, struct List *l, int pc, int32_t pos)
{
    int nslots = x->nslots, at = nslots <= 2 ? x->g->follow_at[pc] : -1;
    if (at < 0) {
        add(x, l, pc, pos);
        return;
    }
    const int32_t *work = x->work;
    for (const int *f = x->g->follow + at; (pc = *f) >= 0; f++) {
        int k = l->where[pc];
        if ((unsigned)k < (unsigned)l->n && l->pcs[k] == pc) {
            if (nslots == 0 || work[0] >= l->slots[k * 2])
                continue;
        } else {
            k = l->n++;
            l->pcs[k] = pc;
            l->where[pc] = k;
            l->eat[l->neat++] = k;
        }
        copy(l->slots + (size_t)k * (size_t)nslots, work, nslots);
    }
}

static bool has(const struct List *l, int pc)
{
    int k = l->where[pc];
    return k < l->n && l->pcs[k] == pc;
}

// p のバイトから一致が始まりうるか
static inline bool first_ok(const struct re_guts *g, const char *p, const char *end)
{
    return p < end && (g->first[(unsigned char)*p >> 5] >> ((unsigned char)*p & 31) & 1);
}

// 一致が始まりうる次の位置（なければ NULL）
static const char *next_start(const Exec *x, const char *p)
{
    const struct re_guts *g = x->g;
    if (!g->skip)
        return p;
    if (g->prefix)
        return p < x->end ? memmem(p, (size_t)(x->end - p), g->prefix, g->nprefix) : nullptr;
    if (g->only >= 0)
        return p < x->end ? memchr(p, g->only, (size_t)(x->end - p)) : nullptr;
    for (; p < x->end; p++)
        if (first_ok(g, p, x->end))
            return p;
    return nullptr;
}

static int run_nfa(Exec *x)
{
    const struct re_guts *g = x->g;
    size_t n = (size_t)g->n, slots = (size_t)x->nslots;
    int *ints = malloc(sizeof *ints * n * 6);
    int32_t *sl = slots ? malloc(sizeof *sl * (n * 2 + 1) * slots) : nullptr;
    if (!ints || (slots && !sl)) {
        free(ints);
        free(sl);
        return REG_ESPACE;
    }
    memset(ints, 0, sizeof *ints * n * 6);
    x->lists[0] = (struct List){0, ints, ints + n, 0, ints + 4 * n, sl};
    x->lists[1] = (struct List){0, ints + 2 * n, ints + 3 * n, 0, ints + 5 * n, slots ? sl + n * slots : nullptr};
    x->work = slots ? sl + 2 * n * slots : nullptr;
    struct List *cur = &x->lists[0], *next = &x->lists[1];
    const char *p = x->begin;
    x->before = char_before(x, p);
    int len = 0;
    int32_t c = p < x->end ? re_decode(p, x->end, &len) : NO_CHAR;     // p の文字と長さ
    for (;;) {
        if (cur->n == 0) {
            if (x->found || (g->anchored && p > x->str))
                break;
            const char *q = next_start(x, p);
            if (!q)
                break;
            if (q != p) {
                x->before = char_before(x, q);
                p = q;
                c = p < x->end ? re_decode(p, x->end, &len) : NO_CHAR;
            }
        }
        x->after = c;
        int32_t pos = (int32_t)(p - x->str);
        // 頭の .* がまだ続いていれば、ここから始めても、それより右になるだけ
        if (!x->found && !(g->anchored && p > x->str) && !(g->dots >= 0 && has(cur, g->dots))) {
            for (size_t i = 0; i < slots; i++)
                x->work[i] = -1;
            if (slots)
                x->work[0] = pos;
            go(x, cur, 0, pos);
        }
        // 1 文字進む。次の位置の前後の文字は、add の中の assert が見る
        next->n = next->neat = 0;
        const char *p2 = p + len;
        int len2 = 0;
        int32_t c2 = c == NO_CHAR || p2 >= x->end ? NO_CHAR : (signed char)*p2 >= 0 ? (len2 = 1, *p2) : re_decode(p2, x->end, &len2);
        x->before = c;
        x->after = c2;
        for (int e = 0; e < cur->neat; e++) {
            int k = cur->eat[e];
            const Inst *i = &g->in[cur->pcs[k]];
            const int32_t *s = slots ? cur->slots + (size_t)k * slots : nullptr;
            if (x->found && s[0] > x->best[0])
                continue;           // もっと左の一致がある
            if (i->op == I_MATCH) {
                if (!slots) {
                    x->found = true;
                    goto done;
                }
                copy(x->work, s, (int)slots);
                x->work[1] = pos;
                if (!x->found || better(g, x->work, x->best, x->nslots))
                    memcpy(x->best, x->work, sizeof *s * slots);
                x->found = true;
            } else if (c != NO_CHAR && eats(g, i, c)) {
                copy(x->work, s, (int)slots);
                go(x, next, cur->pcs[k] + 1, pos + len);
            }
        }
        if (c == NO_CHAR)
            break;
        p = p2;
        c = c2;
        len = len2;
        struct List *t = cur;
        cur = next;
        next = t;
    }
done:
    free(ints);
    free(sl);
    return x->found ? 0 : REG_NOMATCH;
}

// ---- 後方参照のあるパターン ----

// やり直すところ: pc >= 0 なら pc を pos から、-1 なら場所 pos を val に戻す
typedef struct {
    int pc;
    int32_t pos, val;
} Try;

typedef struct {
    Try *t;
    int n, cap;
} Tries;

static bool push(Tries *s, int pc, int32_t pos, int32_t val)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 256;
        Try *t = realloc(s->t, sizeof *t * (size_t)cap);
        if (!t)
            return false;
        s->t = t;
        s->cap = cap;
    }
    s->t[s->n++] = (Try){pc, pos, val};
    return true;
}

// 覚えた文字列（from〜to）と同じものが pos にあれば、その終わり。なければ -1
static int32_t same_text(const Exec *x, int32_t from, int32_t to, int32_t pos)
{
    const char *a = x->str + from, *ae = x->str + to, *b = x->str + pos;
    if (!(x->g->flags & REG_ICASE))
        return x->end - b >= ae - a && !memcmp(a, b, (size_t)(ae - a)) ? pos + (to - from) : -1;
    while (a < ae) {
        int la, lb;
        if (b >= x->end || re_fold(re_decode(a, ae, &la)) != re_fold(re_decode(b, x->end, &lb)))
            return -1;
        a += la;
        b += lb;
    }
    return (int32_t)(b - x->str);
}

// start から始まる一致のうち、いちばん長いもの。すべての道を試す
static int backtrack_from(Exec *x, Tries *st, int32_t *slot, int nslots, int32_t start, long *steps)
{
    const struct re_guts *g = x->g;
    int32_t endpos = (int32_t)(x->end - x->str);
    for (int i = 0; i < nslots; i++)
        slot[i] = -1;
    slot[0] = start;
    st->n = 0;
    if (!push(st, 0, start, 0))
        return REG_ESPACE;
    while (st->n > 0) {
        Try t = st->t[--st->n];
        if (t.pc < 0) {
            slot[t.pos] = t.val;
            continue;
        }
        int pc = t.pc;
        int32_t pos = t.pos;
        for (bool go = true; go;) {
            if (++*steps > MAX_STEPS)
                return REG_ESPACE;
            const Inst *i = &g->in[pc];
            const char *p = x->str + pos;
            int len = 0, where = -1;
            int32_t c;
            switch (i->op) {
            case I_JMP:
                pc = i->x;
                break;
            case I_SPLIT:
                if (!push(st, i->y, pos, 0))
                    return REG_ESPACE;
                pc = i->x;
                break;
            case I_SAVE:
                where = i->x;
                pc++;
                break;
            case I_MARK:
                where = (g->nsub + 1) * 2 + i->x;
                pc++;
                break;
            case I_LOOP:                // 空の繰り返しなら、もう戻らない
                if (slot[(g->nsub + 1) * 2 + i->x] == pos) {
                    pc++;
                    break;
                }
                if (!push(st, pc + 1, pos, 0))
                    return REG_ESPACE;
                pc = i->y;
                break;
            case I_ASSERT:
                go = check(x, i->x, char_before(x, p), char_at(x, p));
                pc++;
                break;
            case I_BACKREF:
                pos = slot[i->x * 2 + 1] < 0 ? -1 : same_text(x, slot[i->x * 2], slot[i->x * 2 + 1], pos);
                go = pos >= 0;
                pc++;
                break;
            case I_MATCH:
                slot[1] = pos;
                if (!x->found || better(g, slot, x->best, x->nslots ? x->nslots : 2)) {
                    if (x->nslots)
                        memcpy(x->best, slot, sizeof *slot * (size_t)x->nslots);
                    x->found = true;
                }
                if (pos == endpos || x->nslots == 0)
                    return 0;           // これより長いものはない
                go = false;
                break;
            default:
                c = p < x->end ? re_decode(p, x->end, &len) : NO_CHAR;
                go = c != NO_CHAR && eats(g, i, c);
                pos += len;
                pc++;
            }
            if (where >= 0) {
                if (!push(st, -1, where, slot[where]))
                    return REG_ESPACE;
                slot[where] = pos;
            }
        }
    }
    return 0;
}

static int run_backtrack(Exec *x)
{
    int nslots = (x->g->nsub + 1) * 2 + x->g->nmarks, r = 0;
    int32_t *slot = malloc(sizeof *slot * (size_t)nslots);
    Tries st = {0};
    long steps = 0;
    if (!slot)
        return REG_ESPACE;
    for (const char *p = x->begin; p <= x->end && !(x->g->anchored && p > x->str);) {
        if (!(p = next_start(x, p)))
            break;
        r = backtrack_from(x, &st, slot, nslots, (int32_t)(p - x->str), &steps);
        if (r || x->found)
            break;
        int len = 1;
        if (p < x->end)
            re_decode(p, x->end, &len);
        p += len;
    }
    free(slot);
    free(st.t);
    return r ? r : x->found ? 0 : REG_NOMATCH;
}

int regexec(const regex_t *restrict re, const char *restrict str, size_t nmatch, regmatch_t pm[restrict], int eflags)
{
    const struct re_guts *g = re->re_g;
    if (re->re_magic != MAGIC || !g)
        return REG_BADPAT;
    Exec x = {.g = g, .str = str, .eflags = eflags};
    if (eflags & REG_STARTEND) {
        x.begin = str + pm[0].rm_so;
        x.end = str + pm[0].rm_eo;
    } else {
        x.begin = str;
        x.end = str + strlen(str);
    }
    if (g->flags & REG_NOSUB)
        nmatch = 0;
    const char *start = g->anchored ? x.begin : next_start(&x, x.begin);
    if (!start || (g->anchored && (start > str || (g->skip && !first_ok(g, start, x.end)))))
        return REG_NOMATCH;
    size_t groups = nmatch < (size_t)g->nsub + 1 ? nmatch : (size_t)g->nsub + 1;
    int32_t few[20], *best = few;
    if (groups > 10 && !(best = malloc(sizeof *best * groups * 2)))
        return REG_ESPACE;
    x.nslots = (int)groups * 2;
    x.best = best;
    int r = 0;
    if (g->literal) {
        best[0] = (int32_t)(start - str);
        best[1] = best[0] + (int32_t)g->nprefix;
    } else {
        x.begin = start;
        r = g->backref ? run_backtrack(&x) : run_nfa(&x);
    }
    if (r == 0)
        for (size_t i = 0; i < nmatch; i++) {
            bool set = i < groups && best[i * 2] >= 0 && best[i * 2 + 1] >= 0;
            pm[i].rm_so = set ? best[i * 2] : -1;
            pm[i].rm_eo = set ? best[i * 2 + 1] : -1;
        }
    if (best != few)
        free(best);
    return r;
}
