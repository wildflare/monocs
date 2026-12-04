// run -d: アプリの中で止めて調べるデバッガー（2026-12-04。ユーザーと合意: gdb に似たコマンドを Monocs の中で）。
//
// しくみ: アプリは OS と同じ EL1 で動くので、止めたい番地の命令を BRK（BRK_STOP）に書き換え、その例外
// （os/kernel/exception.c の debug_brk_hook）の中で (mdb) のコマンドを受ける。待つ間は割り込みを受ける。
// 止まった後に進めるときは、そこに BRK を置いたまま、元の命令だけを別の場所（コアごとの slot）で動かしてから
// 戻る（displaced。分岐・adr・adrp・ldr のリテラルは、レジスタの値から計算する）。
// next・step・finish は一時的な BRK で: next は今の関数の「別の行の始まり」と戻り先、step はそれに加えて
// すべての関数の最初の行、finish は戻り先。戻り先は呼び出し元のフレーム（x29）が合うときだけ止まる（再帰）。
// Ctrl-C は、アプリのコードの中なら次のタイマー割り込みでその場で、OS の中（printf・sleep など）なら、
// すべての行の始まりに一時的な BRK を置いて次の行で止める。
// 変数は run -g と同じ表（cc/codegen.c の emit_dbg_table。型の形で構造体のメンバー・配列・ポインタをたどる）。
// ほかのコアのスレッドは止めない（BRK に当たっても、元の命令を動かして続ける）。
#include "debug.h"
#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../kernel/app.h"
#include "../kernel/exception.h"
#include "../kernel/lock.h"
#include "../kernel/memory.h"
#include "../kernel/mmu.h"
#include "../kernel/smp.h"
#include "../kernel/sysreg.h"
#include "../drivers/uart.h"
#include "../shell/lineedit.h"

void __clear_cache(void *begin, void *end);

#define BRK_STOP    (0xD4200000u | (0x7D0u << 5))   // brk #0x7d0: ブレークポイント
#define BRK_BACK    (0xD4200000u | (0x7D1u << 5))   // brk #0x7d1: slot で元の命令を動かした後
#define IMM_STOP    0x7D0
#define IMM_BACK    0x7D1

// ---- run -g の変数の表（cc/codegen.c の emit_dbg_table）----

typedef struct {
    uint64_t fn, n;
    const char *structs;
} DbgHead;

// 表を順にたどる: i 番目（すべてのオブジェクトの表を通して）
static bool table_at(SlimccImage *img, int want, const DbgHead **head, const DbgVar **vars)
{
    const void *data;
    size_t size;
    int k = 0;
    for (int r = 0; slimcc_debug_vars(img, r, &data, &size); r++) {
        const uint8_t *p = data, *end = p + size;
        while (p + sizeof(DbgHead) <= end) {
            const DbgHead *h = (const DbgHead *)p;
            const DbgVar *v = (const DbgVar *)(p + sizeof(DbgHead));
            if (h->n > 4096 || (const uint8_t *)(v + h->n) > end)
                break;
            if (k++ == want) {
                *head = h;
                *vars = v;
                return true;
            }
            // 次の表: 変数の後ろの名前・型の文字列と構造体の表を飛ばして、8 にそろえる
            const uint8_t *q = (const uint8_t *)(v + h->n);
            for (uint64_t i = 0; i < 2 * h->n + 1 && q < end; i++) {
                const uint8_t *z = memchr(q, 0, (size_t)(end - q));
                q = z ? z + 1 : end;
            }
            p = (const uint8_t *)(((uintptr_t)q + 7) & ~(uintptr_t)7);
        }
    }
    return false;
}

const DbgVar *dbg_vars_of(SlimccImage *img, uint64_t fn, int *n, const char **structs)
{
    const DbgHead *h;
    const DbgVar *v;
    for (int i = 0; table_at(img, i, &h, &v); i++)
        if (h->fn && h->fn == fn) {
            *n = (int)h->n;
            if (structs)
                *structs = h->structs;
            return v;
        }
    return nullptr;
}

const DbgVar *dbg_global_table(SlimccImage *img, int want, int *n, const char **structs)
{
    const DbgHead *h;
    const DbgVar *v;
    int k = 0;
    for (int i = 0; table_at(img, i, &h, &v); i++)
        if (!h->fn && k++ == want) {
            *n = (int)h->n;
            *structs = h->structs;
            return v;
        }
    return nullptr;
}

bool dbg_vars_any(SlimccImage *img)
{
    const void *d;
    size_t s;
    return slimcc_debug_vars(img, 0, &d, &s);
}

// ---- 状態 ----

typedef struct {
    uint64_t addr, fn;
    const char *file;
    int line;
} LineStart;

typedef struct {
    int num;
    uint64_t addr;
    char what[128];
    bool enabled, temporary;
    int hits;
} Breakpoint;

enum { K_USER, K_LINE, K_RET, K_ENTRY, K_ANY };
typedef struct {
    uint64_t addr;
    uint8_t kind;
    uint64_t fp;    // K_LINE: このフレームのときだけ。K_RET: 戻った先のフレーム（x29）
} Temp;

enum { M_CONT, M_NEXT, M_STEP, M_FINISH };

static struct {
    bool active, started, in_repl;
    SlimccImage *img;
    const char *path;
    uint64_t lo, hi;            // アプリのコード・データ（BRK を置けるところ）
    int depth;                  // このアプリの app_depth
    LineStart *ls;
    int nls;
    Breakpoint *bps;
    int nbps, capbps, next_num;
    Temp *temps;
    int ntemps, captemps;
    int mode;
    char last_cmd[64];
    int frame_sel;              // up・down で選んだフレーム
    const char *list_file;      // list の続き
    int list_line;
    int nvals;                  // print の $N
    uint64_t last_fn;           // 前に止まった関数（変われば、関数の名前も出す）
    volatile bool intr_req;     // Ctrl-C が押された（次のタイマー割り込みで止める）
    bool killed;                // quit で止めた
} S;

// 置いた BRK（番地と元の命令）。ほかのコアの BRK でも読むので、変える間はロック
static uint64_t *ins_addr;
static uint32_t *ins_orig;
static int nins, capins;
static atomic_flag ins_lock = ATOMIC_FLAG_INIT;

static void ins_take(void)
{
    while (atomic_flag_test_and_set_explicit(&ins_lock, memory_order_acquire))
        ;
}

static void ins_give(void)
{
    atomic_flag_clear_explicit(&ins_lock, memory_order_release);
}

// 元の命令を別の場所で動かす（コアごと。元の命令、brk #0x7d1）
static uint32_t slot[SMP_MAX_CORES][4] __attribute__((aligned(16)));
static uint64_t slot_pc[SMP_MAX_CORES];

// ---- メモリ ----

static bool readable(uint64_t a, uint64_t n)
{
    if (a < 0x80000 || a + n < a || a + n > memory_heap_end())
        return false;
    for (uint64_t p = a & ~4095ull; p < a + n; p += 4096)
        if (!mmu_readable(p))
            return false;
    return true;
}

static bool mem_read(uint64_t a, void *buf, uint64_t n)
{
    if (!readable(a, n))
        return false;
    memcpy(buf, (const void *)a, n);
    return true;
}

static bool in_image(uint64_t a)
{
    return a >= S.lo && a + 4 <= S.hi;
}

static void put_insn(uint64_t a, uint32_t v)
{
    *(volatile uint32_t *)a = v;
    __clear_cache((void *)a, (void *)(a + 4));
}

static int ins_find(uint64_t a)
{
    for (int i = 0; i < nins; i++)
        if (ins_addr[i] == a)
            return i;
    return -1;
}

static void insert(uint64_t a)
{
    if (!in_image(a) || (a & 3) || ins_find(a) >= 0)
        return;
    if (nins == capins) {
        capins = capins ? capins * 2 : 64;
        ins_addr = realloc(ins_addr, capins * sizeof *ins_addr);
        ins_orig = realloc(ins_orig, capins * sizeof *ins_orig);
    }
    ins_addr[nins] = a;
    ins_orig[nins] = *(volatile uint32_t *)a;
    nins++;
    put_insn(a, BRK_STOP);
}

static void remove_all(void)
{
    ins_take();
    for (int i = nins - 1; i >= 0; i--)
        put_insn(ins_addr[i], ins_orig[i]);
    nins = 0;
    ins_give();
}

// 予定の一時的な BRK と、有効なブレークポイントを置く
static void apply(void)
{
    ins_take();
    for (int i = 0; i < S.nbps; i++)
        if (S.bps[i].enabled)
            insert(S.bps[i].addr);
    for (int i = 0; i < S.ntemps; i++)
        insert(S.temps[i].addr);
    ins_give();
}

// 元の命令（置いた BRK の下にあるもの）。置いていなければ今の中身
static bool orig_at(uint64_t a, uint32_t *out)
{
    ins_take();
    int k = ins_find(a);
    if (k >= 0)
        *out = ins_orig[k];
    ins_give();
    if (k >= 0)
        return true;
    *out = *(volatile uint32_t *)a;
    return false;
}

// ---- 元の命令を動かして先へ ----

static int64_t sext(uint64_t v, int bits)
{
    return (int64_t)(v << (64 - bits)) >> (64 - bits);
}

static uint64_t reg(const struct trap_frame *f, int r)
{
    return r == 31 ? 0 : f->x[r];
}

static bool cond_holds(int cond, uint64_t spsr)
{
    bool n = spsr >> 31 & 1, z = spsr >> 30 & 1, c = spsr >> 29 & 1, v = spsr >> 28 & 1;
    bool r;
    switch (cond >> 1) {
    case 0: r = z; break;
    case 1: r = c; break;
    case 2: r = n; break;
    case 3: r = v; break;
    case 4: r = c && !z; break;
    case 5: r = n == v; break;
    case 6: r = n == v && !z; break;
    default: r = true; break;
    }
    if ((cond & 1) && cond != 15)
        r = !r;
    return r;
}

// pc の命令 insn を、f のレジスタで動かした（ことにする）。f->elr を次の命令に
static void run_insn(struct trap_frame *f, uint64_t pc, uint32_t i)
{
    if ((i & 0x7C000000) == 0x14000000) {               // b・bl
        if (i & 0x80000000)
            f->x[30] = pc + 4;
        f->elr = pc + (uint64_t)(sext(i & 0x3FFFFFF, 26) * 4);
        return;
    }
    if ((i & 0xFF000010) == 0x54000000) {               // b.cond
        f->elr = cond_holds(i & 15, f->spsr) ? pc + (uint64_t)(sext(i >> 5 & 0x7FFFF, 19) * 4) : pc + 4;
        return;
    }
    if ((i & 0x7E000000) == 0x34000000) {               // cbz・cbnz
        uint64_t v = reg(f, i & 31);
        if (!(i & 0x80000000))
            v &= 0xFFFFFFFF;
        bool take = (v == 0) != ((i >> 24 & 1) != 0);
        f->elr = take ? pc + (uint64_t)(sext(i >> 5 & 0x7FFFF, 19) * 4) : pc + 4;
        return;
    }
    if ((i & 0x7E000000) == 0x36000000) {               // tbz・tbnz
        int bit = (int)((i >> 31) << 5 | (i >> 19 & 31));
        bool set = reg(f, i & 31) >> bit & 1;
        bool take = set == ((i >> 24 & 1) != 0);
        f->elr = take ? pc + (uint64_t)(sext(i >> 5 & 0x3FFF, 14) * 4) : pc + 4;
        return;
    }
    if ((i & 0xFFDFFC1F) == 0xD61F0000 || (i & 0xFFFFFC1F) == 0xD65F0000) {   // br・blr・ret
        uint64_t t = reg(f, i >> 5 & 31);
        if (i & 0x00200000)
            f->x[30] = pc + 4;
        f->elr = t;
        return;
    }
    if ((i & 0x1F000000) == 0x10000000) {               // adr・adrp
        uint64_t imm = (i >> 29 & 3) | (uint64_t)(i >> 5 & 0x7FFFF) << 2;
        uint64_t v = (i & 0x80000000) ? (pc & ~0xFFFull) + (uint64_t)(sext(imm, 21) << 12)
                                      : pc + (uint64_t)sext(imm, 21);
        if ((i & 31) != 31)
            f->x[i & 31] = v;
        f->elr = pc + 4;
        return;
    }
    if ((i & 0x3B000000) == 0x18000000) {               // ldr（リテラル）
        uint64_t a = pc + (uint64_t)(sext(i >> 5 & 0x7FFFF, 19) * 4);
        int opc = (int)(i >> 30), rt = (int)(i & 31);
        if (i & 0x04000000) {                           // s・d・q
            int n = opc == 0 ? 4 : opc == 1 ? 8 : 16;
            __uint128_t v = 0;
            memcpy(&v, (const void *)a, (size_t)n);
            f->q[rt] = v;
        } else if (opc != 3 && rt != 31) {
            if (opc == 0)
                f->x[rt] = *(const uint32_t *)a;
            else if (opc == 1)
                f->x[rt] = *(const uint64_t *)a;
            else
                f->x[rt] = (uint64_t)(int64_t)*(const int32_t *)a;
        }
        f->elr = pc + 4;
        return;
    }
    // ほかの命令: slot で動かし、brk #0x7d1 で戻る
    int c = (int)cpu_id();
    slot[c][0] = i;
    slot[c][1] = BRK_BACK;
    __clear_cache(&slot[c][0], &slot[c][2]);
    slot_pc[c] = pc;
    f->elr = (uint64_t)&slot[c][0];
}

// pc に BRK を置いたまま先へ進める（置いていなければそのまま）
static void step_over(struct trap_frame *f)
{
    uint64_t pc = f->elr;
    uint32_t i;
    if (orig_at(pc, &i))
        run_insn(f, pc, i);
}

// ---- 行と関数 ----

static uint64_t fn_of(uint64_t a)
{
    size_t off;
    return slimcc_symbol_at(S.img, (const void *)a, &off) ? a - off : 0;
}

static const char *fn_name(uint64_t a)
{
    size_t off;
    const char *n = slimcc_symbol_at(S.img, (const void *)a, &off);
    return n ? n : "??";
}

static bool line_of(uint64_t a, const char **file, int *line)
{
    return in_image(a) && slimcc_line_at(S.img, (const void *)a, file, line);
}

static void build_lines(void)
{
    const void *a;
    const char *file;
    int line, cap = 0;
    for (int i = 0; slimcc_line_entry(S.img, i, &a, &file, &line); i++) {
        if (!file)
            continue;
        uint64_t addr = (uint64_t)a;
        if (S.nls && S.ls[S.nls - 1].addr == addr) {   // 同じ番地は後ろの項目
            S.nls--;
        } else if (S.nls && S.ls[S.nls - 1].line == line && !strcmp(S.ls[S.nls - 1].file, file) &&
                   S.ls[S.nls - 1].fn == fn_of(addr)) {
            continue;   // 同じ行の続き
        }
        if (S.nls == cap) {
            cap = cap ? cap * 2 : 256;
            S.ls = realloc(S.ls, cap * sizeof *S.ls);
        }
        S.ls[S.nls++] = (LineStart){addr, fn_of(addr), file, line};
    }
}

// 関数の最初の行の始まり（プロローグの後）
static uint64_t fn_first_line(uint64_t fn)
{
    for (int i = 0; i < S.nls; i++)
        if (S.ls[i].fn == fn)
            return S.ls[i].addr;
    return 0;
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static bool same_file(const char *a, const char *b)
{
    if (!strcmp(a, b))
        return true;
    size_t na = strlen(a), nb = strlen(b);
    // 片方がもう片方の終わり（/ の後）なら同じ
    if (na < nb)
        return b[nb - na - 1] == '/' && !strcmp(b + nb - na, a);
    if (nb < na)
        return a[na - nb - 1] == '/' && !strcmp(a + na - nb, b);
    return false;
}

// ---- ソースの行 ----

static char *src_text;
static const char *src_name;
static int src_nlines;
static const char **src_lines;

static bool load_source(const char *file)
{
    if (src_name && !strcmp(src_name, file))
        return src_text != nullptr;
    free(src_text);
    free(src_lines);
    src_text = nullptr;
    src_lines = nullptr;
    src_nlines = 0;
    src_name = file;
    FILE *fp = fopen(file, "r");
    if (!fp)
        return false;
    size_t cap = 4096, n = 0;
    src_text = malloc(cap);
    size_t k;
    while ((k = fread(src_text + n, 1, cap - n - 1, fp)) > 0) {
        n += k;
        if (n + 1 == cap)
            src_text = realloc(src_text, cap *= 2);
    }
    fclose(fp);
    src_text[n] = '\0';
    int cl = 0;
    for (size_t i = 0; i <= n; i++)
        if (i == 0 || src_text[i - 1] == '\n') {
            if (i == n && i > 0)
                break;
            if (src_nlines == cl) {
                cl = cl ? cl * 2 : 256;
                src_lines = realloc(src_lines, cl * sizeof *src_lines);
            }
            src_lines[src_nlines++] = src_text + i;
        }
    return true;
}

static void print_line(const char *file, int line)
{
    if (!load_source(file) || line < 1 || line > src_nlines) {
        printf("%d\tin %s\n", line, file);
        return;
    }
    const char *p = src_lines[line - 1];
    size_t len = strcspn(p, "\n");
    printf("%d\t%.*s\n", line, (int)len, p);
}

// ---- 型の形（cc/codegen.c の type_desc）----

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

static int64_t t_size(const char *t, const char *st)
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
        return *e == ':' ? n * t_size(e + 1, st) : 0;
    }
    case 's': {
        const char *e = struct_entry(st, atoi(t + 1));
        return e ? strtoll(e + 1, nullptr, 10) : 0;
    }
    default: return 0;
    }
}

// 構造体のメンバー: name を探す。見つかれば位置と型（無名のメンバーの中も）
static bool find_member(const char *t, const char *st, const char *name, int64_t *off, const char **mt, int depth)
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
            if (find_member(ty, st, name, &o2, mt, depth + 1)) {
                *off = o + o2;
                return true;
            }
        }
        e = *next == ',' ? next + 1 : next;
    }
    return false;
}

// ---- 値の表示 ----

typedef struct {
    char *buf;
    size_t len, cap;
} Out;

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
    while (k < 200 && mem_read(p + k, &s[k], 1) && s[k])
        k++;
    if (k == 0 && !readable(p, 1)) {
        out_put(o, " <error: cannot read>");
        return;
    }
    out_put(o, " ");
    quote(o, s, k, k == 200);
}

static void show(Out *o, const char *t, const char *st, uint64_t addr, const uint8_t *imm, int depth);

static void show_scalar(Out *o, const char *t, const char *st, const uint8_t *b)
{
    uint64_t u = 0;
    int64_t sz = t_size(t, st);
    if (sz > 0 && sz <= 8)
        memcpy(&u, b, (size_t)sz);
    switch (*t) {
    case 'b': out_put(o, "%s", u ? "true" : "false"); return;
    case 'c': show_char(o, (int)(int8_t)u); return;
    case 'C': show_char(o, (int)(uint8_t)u); return;
    case 'i': {
        int64_t s = sz >= 8 ? (int64_t)u : sext(u, (int)sz * 8);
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
        else if (t[1] == 'F' && in_image(u))
            out_put(o, " <%s>", fn_name(u));
        else if (u && in_image(u) && fn_of(u) == u)
            out_put(o, " <%s>", fn_name(u));
        return;
    }
    case 'F': out_put(o, "{function} <%s>", fn_name(u)); return;
    default: out_put(o, "<%" PRId64 " bytes>", sz); return;
    }
}

static void show(Out *o, const char *t, const char *st, uint64_t addr, const uint8_t *imm, int depth)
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
            if (!mem_read(addr, s, (uint64_t)k)) {
                out_put(o, "<error: cannot read>");
                return;
            }
            const char *z = memchr(s, 0, (size_t)k);
            size_t len = z ? (size_t)(z - s) : (size_t)k;
            quote(o, s, len, len == (size_t)k && n > k);
            return;
        }
        int64_t es = t_size(et, st);
        out_put(o, "{");
        int64_t lim = n < 200 ? n : 200;
        for (int64_t i = 0; i < lim; i++) {
            if (i)
                out_put(o, ", ");
            show(o, et, st, addr + (uint64_t)(i * es), nullptr, depth + 1);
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
                if (nb > 8 || !mem_read(addr + (uint64_t)off, &v, (uint64_t)nb)) {
                    out_put(o, "?");
                } else {
                    v = bw >= 64 ? v >> bo : (v >> bo) & ((1ull << bw) - 1);
                    if (su == 's' && bw < 64)
                        out_put(o, "%" PRId64, sext(v, bw));
                    else
                        out_put(o, "%" PRIu64, v);
                }
            } else {
                show(o, ty, st, addr + (uint64_t)off, nullptr, depth + 1);
            }
            e = *next == ',' ? next + 1 : next;
            if (o->len + 8 >= o->cap)
                break;
        }
        out_put(o, "}");
        return;
    }
    uint8_t b[16] = {0};
    int64_t sz = t_size(t, st);
    if (imm) {
        memcpy(b, imm, sz > 0 && sz <= 16 ? (size_t)sz : 0);
    } else if (sz <= 0 || sz > 16 || !mem_read(addr, b, (uint64_t)sz)) {
        out_put(o, "<error: cannot read 0x%" PRIx64 ">", addr);
        return;
    }
    show_scalar(o, t, st, b);
}

// ---- フレーム ----

typedef struct {
    uint64_t pc, fp;
} Frame;

static struct trap_frame *cur_f;    // 止まっているときの例外の記録

static int frames(Frame *out, int max)
{
    if (!cur_f)
        return 0;
    int n = 0;
    uint64_t pc = cur_f->elr, fp = cur_f->x[29];
    while (n < max && in_image(pc)) {
        out[n++] = (Frame){pc, fp};
        uint64_t rec[2];
        if ((fp & 7) || !mem_read(fp, rec, 16) || rec[0] <= fp)
            break;
        pc = rec[1] - 4;    // 呼んだ命令
        fp = rec[0];
    }
    return n;
}

static void print_where(const char *pre, uint64_t pc, bool exact)
{
    const char *file;
    int line;
    if (exact)
        printf("%s%s", pre, fn_name(pc));
    else
        printf("%s0x%016" PRIx64 " in %s", pre, pc + 4, fn_name(pc));
    if (line_of(pc, &file, &line))
        printf(" at %s:%d", base_name(file), line);
    printf("\n");
}

// ---- 式（print）----

typedef struct {
    const char *t;          // 型の形
    const char *st;         // 構造体の表
    uint64_t addr;
    bool lval;
    uint8_t imm[16];
} Val;

static char tpool[4096];
static size_t tpool_used;

static const char *ptr_to(const char *t)
{
    size_t n = strlen(t) + 2;
    if (tpool_used + n > sizeof tpool)
        return "pv";
    char *p = tpool + tpool_used;
    p[0] = 'p';
    strcpy(p + 1, t);
    tpool_used += n;
    return p;
}

typedef struct {
    const char *s;
    const char *err;
} Parser;

static void skip_ws(Parser *p)
{
    while (*p->s == ' ' || *p->s == '\t')
        p->s++;
}

static bool lookup_var(const char *name, Val *v)
{
    Frame fr[64];
    int n = frames(fr, 64);
    if (n > 0) {
        int k = S.frame_sel < n ? S.frame_sel : n - 1;
        int cnt;
        const char *st;
        const DbgVar *vars = dbg_vars_of(S.img, fn_of(fr[k].pc), &cnt, &st);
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
    for (int g = 0; (vars = dbg_global_table(S.img, g, &cnt, &st)); g++)
        for (int i = 0; i < cnt; i++)
            if (!strcmp(vars[i].name, name)) {
                const char *bar = strchr(vars[i].type, '|');
                *v = (Val){bar ? bar + 1 : "x0", st, (uint64_t)vars[i].addr, true, {0}};
                return true;
            }
    void *fa = slimcc_symbol(S.img, name);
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
    int64_t sz = t_size(v->t, v->st);
    if (!strchr("bcCiup", *v->t) || sz <= 0 || sz > 8)
        return false;
    if (v->lval) {
        if (!mem_read(v->addr, b, (uint64_t)sz))
            return false;
    } else {
        memcpy(b, v->imm, (size_t)sz);
    }
    uint64_t u = 0;
    memcpy(&u, b, (size_t)sz);
    *out = (*v->t == 'i' || *v->t == 'c') && sz < 8 ? sext(u, (int)sz * 8) : (int64_t)u;
    return true;
}

static void set_int(Val *v, int64_t x)
{
    *v = (Val){"i8", nullptr, 0, false, {0}};
    memcpy(v->imm, &x, 8);
}

static bool parse_expr(Parser *p, Val *v);

static bool parse_primary(Parser *p, Val *v)
{
    skip_ws(p);
    const char *s = p->s;
    if (*s == '(') {
        p->s++;
        if (!parse_expr(p, v))
            return false;
        skip_ws(p);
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
        if (!cur_f) {
            p->err = "the program is not stopped";
            return false;
        }
        if (!strcmp(r, "pc"))
            x = (int64_t)cur_f->elr;
        else if (!strcmp(r, "sp"))
            x = (int64_t)((uint64_t)cur_f + sizeof *cur_f);
        else if (!strcmp(r, "fp"))
            x = (int64_t)cur_f->x[29];
        else if (!strcmp(r, "lr"))
            x = (int64_t)cur_f->x[30];
        else if (r[0] == 'x' && isdigit((unsigned char)r[1]) && atoi(r + 1) <= 30)
            x = (int64_t)cur_f->x[atoi(r + 1)];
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
        skip_ws(p);
        if (*p->s == '[') {
            p->s++;
            Val idx;
            if (!parse_expr(p, &idx))
                return false;
            skip_ws(p);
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
            v->addr += (uint64_t)(i * t_size(v->t, v->st));
        } else if (*p->s == '.' || (p->s[0] == '-' && p->s[1] == '>')) {
            bool arrow = *p->s == '-';
            p->s += arrow ? 2 : 1;
            skip_ws(p);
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
            if (!find_member(v->t, v->st, name, &off, &mt, 0)) {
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
    skip_ws(p);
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
            const char *t = ptr_to(*v->t == 'a' && strchr(v->t, ':') ? v->t : v->t);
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
static bool parse_expr(Parser *p, Val *v)
{
    if (!parse_unary(p, v))
        return false;
    for (;;) {
        skip_ws(p);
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
            int64_t es = t_size(v->t + 1, v->st);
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

static void cmd_print(const char *arg)
{
    if (!*arg) {
        printf("usage: print EXPR\n");
        return;
    }
    tpool_used = 0;
    Parser p = {arg, nullptr};
    Val v;
    if (!parse_expr(&p, &v) || (skip_ws(&p), *p.s && !p.err)) {
        printf("%s\n", p.err ? p.err : "A syntax error in expression.");
        return;
    }
    char buf[4096];
    Out o = {buf, 0, sizeof buf};
    show(&o, v.t, v.st, v.addr, v.lval ? nullptr : v.imm, 0);
    printf("$%d = %s\n", ++S.nvals, buf);
}

static void cmd_info_locals(void)
{
    Frame fr[64];
    int n = frames(fr, 64);
    if (n == 0) {
        printf("No frame selected.\n");
        return;
    }
    int k = S.frame_sel < n ? S.frame_sel : n - 1;
    int cnt;
    const char *st;
    const DbgVar *vars = dbg_vars_of(S.img, fn_of(fr[k].pc), &cnt, &st);
    if (!vars || !cnt) {
        printf("No locals.\n");
        return;
    }
    for (int i = 0; i < cnt; i++) {
        char buf[2048];
        Out o = {buf, 0, sizeof buf};
        const char *bar = strchr(vars[i].type, '|');
        show(&o, bar ? bar + 1 : "x0", st, fr[k].fp + (uint64_t)vars[i].addr, nullptr, 0);
        printf("%s = %s\n", vars[i].name, buf);
    }
}

static void cmd_bt(void)
{
    Frame fr[64];
    int n = frames(fr, 64);
    if (n == 0) {
        printf("No stack.\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        char pre[16];
        snprintf(pre, sizeof pre, "#%-2d ", i);
        print_where(pre, fr[i].pc, i == 0);
    }
}

static void show_frame(int k)
{
    Frame fr[64];
    int n = frames(fr, 64);
    if (k >= n)
        return;
    char pre[16];
    snprintf(pre, sizeof pre, "#%-2d ", k);
    print_where(pre, fr[k].pc, k == 0);
    const char *file;
    int line;
    if (line_of(fr[k].pc, &file, &line)) {
        print_line(file, line);
        S.list_file = file;
        S.list_line = line;
    }
}

// ---- ブレークポイント ----

// LOC（関数の名前、FILE:LINE、LINE、*番地）の番地
static uint64_t resolve(const char *loc, char *what, size_t cap)
{
    if (*loc == '*') {
        uint64_t a = strtoull(loc + 1, nullptr, 0);
        snprintf(what, cap, "%s", fn_name(a));
        return in_image(a) ? a : 0;
    }
    const char *colon = strrchr(loc, ':');
    bool numeric = true;
    for (const char *q = colon ? colon + 1 : loc; *q; q++)
        if (!isdigit((unsigned char)*q))
            numeric = false;
    if (numeric && (colon ? colon[1] : loc[0])) {
        int line = atoi(colon ? colon + 1 : loc);
        char file[256] = "";
        if (colon)
            snprintf(file, sizeof file, "%.*s", (int)(colon - loc), loc);
        else if (S.list_file)
            snprintf(file, sizeof file, "%s", S.list_file);
        // その行（なければ後ろでいちばん近い行）の、いちばん前の番地
        int best = -1;
        for (int i = 0; i < S.nls; i++) {
            if (file[0] && !same_file(file, S.ls[i].file))
                continue;
            if (S.ls[i].line < line)
                continue;
            if (best < 0 || S.ls[i].line < S.ls[best].line ||
                (S.ls[i].line == S.ls[best].line && S.ls[i].addr < S.ls[best].addr))
                best = i;
        }
        if (best < 0)
            return 0;
        snprintf(what, cap, "%s at %s:%d", fn_name(S.ls[best].addr), base_name(S.ls[best].file), S.ls[best].line);
        return S.ls[best].addr;
    }
    void *fa = slimcc_symbol(S.img, loc);
    if (!fa || !in_image((uint64_t)fa))
        return 0;
    uint64_t a = fn_first_line((uint64_t)fa);
    if (!a)
        a = (uint64_t)fa;
    const char *file;
    int line;
    if (line_of(a, &file, &line))
        snprintf(what, cap, "%s at %s:%d", loc, base_name(file), line);
    else
        snprintf(what, cap, "%s", loc);
    return a;
}

static void cmd_break(const char *arg, bool temporary)
{
    char what[128];
    char loc[128];
    if (!*arg) {
        if (!cur_f) {
            printf("usage: break FUNCTION | FILE:LINE | LINE\n");
            return;
        }
        snprintf(loc, sizeof loc, "*%" PRIu64, cur_f->elr);
        arg = loc;
    }
    uint64_t a = resolve(arg, what, sizeof what);
    if (!a) {
        printf("Function \"%s\" not defined (or no line there).\n", arg);
        return;
    }
    if (S.nbps == S.capbps) {
        S.capbps = S.capbps ? S.capbps * 2 : 16;
        S.bps = realloc(S.bps, S.capbps * sizeof *S.bps);
    }
    Breakpoint *b = &S.bps[S.nbps++];
    *b = (Breakpoint){++S.next_num, a, "", true, temporary, 0};
    snprintf(b->what, sizeof b->what, "%s", what);
    printf("%s %d at 0x%" PRIx64 ": %s.\n", temporary ? "Temporary breakpoint" : "Breakpoint", b->num, a, what);
}

static void cmd_delete(const char *arg)
{
    if (!*arg) {
        S.nbps = 0;
        return;
    }
    int num = atoi(arg);
    for (int i = 0; i < S.nbps; i++)
        if (S.bps[i].num == num) {
            memmove(&S.bps[i], &S.bps[i + 1], (size_t)(S.nbps - i - 1) * sizeof *S.bps);
            S.nbps--;
            return;
        }
    printf("No breakpoint number %d.\n", num);
}

static void cmd_enable(const char *arg, bool on)
{
    int num = atoi(arg);
    for (int i = 0; i < S.nbps; i++)
        if (!*arg || S.bps[i].num == num)
            S.bps[i].enabled = on;
}

static void cmd_info_break(void)
{
    if (!S.nbps) {
        printf("No breakpoints.\n");
        return;
    }
    printf("Num     Type           Disp Enb Address            What\n");
    for (int i = 0; i < S.nbps; i++) {
        Breakpoint *b = &S.bps[i];
        printf("%-7d breakpoint     %-4s %-3s 0x%016" PRIx64 " in %s\n", b->num, b->temporary ? "del" : "keep",
               b->enabled ? "y" : "n", b->addr, b->what);
        if (b->hits)
            printf("\tbreakpoint already hit %d time%s\n", b->hits, b->hits == 1 ? "" : "s");
    }
}

static void cmd_list(const char *arg)
{
    if (*arg) {
        char what[128];
        uint64_t a = resolve(arg, what, sizeof what);
        const char *file;
        int line;
        if (a && line_of(a, &file, &line)) {
            S.list_file = file;
            S.list_line = line - 5 > 1 ? line - 5 : 1;
        } else {
            printf("No line for \"%s\".\n", arg);
            return;
        }
    } else if (S.list_file && S.list_line > 0 && strcmp(S.last_cmd, "list") && strcmp(S.last_cmd, "l")) {
        S.list_line = S.list_line - 5 > 1 ? S.list_line - 5 : 1;
    }
    if (!S.list_file || !load_source(S.list_file)) {
        printf("No source file.\n");
        return;
    }
    if (S.list_line > src_nlines) {
        printf("Line number %d out of range; \"%s\" has %d lines.\n", S.list_line, S.list_file, src_nlines);
        return;
    }
    for (int i = 0; i < 10 && S.list_line <= src_nlines; i++, S.list_line++)
        print_line(S.list_file, S.list_line);
}

// ---- 進め方の予定 ----

static void temp_add(uint64_t a, int kind, uint64_t fp)
{
    if (!in_image(a))
        return;
    if (S.ntemps == S.captemps) {
        S.captemps = S.captemps ? S.captemps * 2 : 64;
        S.temps = realloc(S.temps, S.captemps * sizeof *S.temps);
    }
    S.temps[S.ntemps++] = (Temp){a, (uint8_t)kind, fp};
}

// 今のフレーム（pc・fp）から next・step
static void plan_next(uint64_t pc, uint64_t fp, bool step)
{
    S.ntemps = 0;
    const char *file = nullptr;
    int line = 0;
    line_of(pc, &file, &line);
    uint64_t fn = fn_of(pc);
    // 今いる行のかけらの始まり（ループで戻ってきたら止まる）。同じ行のほかのかけらでは止まらない
    uint64_t cur_start = 0;
    for (int i = 0; i < S.nls; i++)
        if (S.ls[i].fn == fn && S.ls[i].addr <= pc)
            cur_start = S.ls[i].addr;
    for (int i = 0; i < S.nls; i++) {
        if (S.ls[i].fn != fn)
            continue;
        if (file && S.ls[i].line == line && !strcmp(S.ls[i].file, file) && S.ls[i].addr != cur_start)
            continue;
        temp_add(S.ls[i].addr, K_LINE, fp);
    }
    // 戻り先（呼び出し元のフレームに戻ったときだけ）
    uint64_t rec[2];
    if (!(fp & 7) && mem_read(fp, rec, 16))
        temp_add(rec[1], K_RET, rec[0]);
    if (step) {
        for (int i = 0; i < S.nls; i++)
            if (i == 0 || S.ls[i].fn != S.ls[i - 1].fn)
                temp_add(S.ls[i].addr, K_ENTRY, 0);
    }
}

static void plan_interrupt(void)
{
    for (int i = 0; i < S.nls; i++)
        temp_add(S.ls[i].addr, K_ANY, 0);
}

// ---- コマンドを受ける ----

enum { R_STAY, R_RUN, R_QUIT };

static int read_command(char *buf, int size)
{
    if (isatty(0)) {
        bool raw = uart_get_raw();
        uart_set_raw(true);     // Ctrl-C はキーとして（行を捨てる）
        int n;
        do
            n = line_edit("(mdb) ", buf, size, nullptr, false);
        while (n == LINE_EDIT_CANCEL);
        uart_set_raw(raw);
        return n;
    }
    printf("(mdb) ");
    fflush(stdout);
    if (!fgets(buf, size, stdin)) {
        printf("\n");
        return LINE_EDIT_EOF;
    }
    buf[strcspn(buf, "\n")] = '\0';
    printf("%s\n", buf);
    return (int)strlen(buf);
}

static void help(void)
{
    printf("break LOC (b)        stop at LOC: FUNCTION, FILE:LINE, LINE or *ADDRESS\n"
           "tbreak LOC           stop once at LOC\n"
           "delete [N] (d)       delete breakpoint N (all)\n"
           "disable [N]/enable [N]\n"
           "info break (i b)     list breakpoints\n"
           "run (r)              start the program;  start: run and stop in main\n"
           "continue (c)         run to the next breakpoint\n"
           "next (n)             run to the next line (over calls)\n"
           "step (s)             run to the next line (into calls)\n"
           "finish (fin)         run until the current function returns\n"
           "print EXPR (p)       show a variable: x, *p, p->x, s.a, a[3], &x, $pc, $x0\n"
           "info locals (i lo)   show the local variables\n"
           "backtrace (bt)       show the calls;  up, down, frame N: choose a frame\n"
           "list [LOC] (l)       show the source\n"
           "quit (q)             stop the program and the debugger\n"
           "Ctrl-C while the program runs stops it at the next line. An empty line repeats next, step,\n"
           "continue and list.\n");
}

// 1 つのコマンド。stopped: プログラムが止まっている（false なら始める前）
static int do_command(char *line, bool stopped)
{
    char *s = line;
    while (*s == ' ' || *s == '\t')
        s++;
    if (!*s) {
        if (!strcmp(S.last_cmd, "next") || !strcmp(S.last_cmd, "n") || !strcmp(S.last_cmd, "step") ||
            !strcmp(S.last_cmd, "s") || !strcmp(S.last_cmd, "continue") || !strcmp(S.last_cmd, "c") ||
            !strcmp(S.last_cmd, "list") || !strcmp(S.last_cmd, "l"))
            s = S.last_cmd;
        else
            return R_STAY;
    }
    char cmd[64];
    size_t n = strcspn(s, " \t");
    snprintf(cmd, sizeof cmd, "%.*s", (int)(n < 63 ? n : 63), s);
    const char *arg = s + n;
    while (*arg == ' ' || *arg == '\t')
        arg++;
    char argbuf[256];
    snprintf(argbuf, sizeof argbuf, "%s", arg);
    size_t al = strlen(argbuf);
    while (al && argbuf[al - 1] == ' ')
        argbuf[--al] = '\0';
    arg = argbuf;
    if (s != S.last_cmd)
        snprintf(S.last_cmd, sizeof S.last_cmd, "%s", cmd);

#define IS(a, b) (!strcmp(cmd, a) || !strcmp(cmd, b))
    if (IS("help", "h")) {
        help();
    } else if (IS("break", "b") || !strcmp(cmd, "br")) {
        cmd_break(arg, false);
    } else if (!strcmp(cmd, "tbreak")) {
        cmd_break(arg, true);
    } else if (IS("delete", "d")) {
        cmd_delete(arg);
    } else if (!strcmp(cmd, "disable") || !strcmp(cmd, "enable")) {
        cmd_enable(arg, cmd[0] == 'e');
    } else if (IS("info", "i")) {
        if (!strncmp(arg, "b", 1))
            cmd_info_break();
        else if (!strncmp(arg, "lo", 2))
            cmd_info_locals();
        else if (!strncmp(arg, "f", 1) || !strncmp(arg, "s", 1))
            cmd_bt();
        else
            printf("usage: info break | info locals\n");
    } else if (IS("list", "l")) {
        cmd_list(arg);
    } else if (IS("print", "p") || !strcmp(cmd, "output")) {
        cmd_print(arg);
    } else if (IS("quit", "q") || !strcmp(cmd, "kill")) {
        return R_QUIT;
    } else if (!stopped) {
        if (IS("run", "r") || IS("continue", "c")) {
            S.mode = M_CONT;
            return R_RUN;
        }
        if (!strcmp(cmd, "start")) {
            cmd_break("main", true);
            S.mode = M_CONT;
            return R_RUN;
        }
        printf("The program is not being run.\n");
    } else if (IS("backtrace", "bt") || !strcmp(cmd, "where")) {
        cmd_bt();
    } else if (!strcmp(cmd, "up") || !strcmp(cmd, "down") || IS("frame", "f")) {
        Frame fr[64];
        int nf = frames(fr, 64);
        int k = S.frame_sel;
        int cnt = *arg ? atoi(arg) : 1;
        if (cmd[0] == 'u')
            k += cnt;
        else if (cmd[0] == 'd')
            k -= cnt;
        else if (*arg)
            k = atoi(arg);
        if (k < 0 || k >= nf) {
            printf(k < 0 ? "Bottom (innermost) frame selected; you cannot go down.\n"
                         : "Initial frame selected; you cannot go up.\n");
        } else {
            S.frame_sel = k;
            show_frame(k);
        }
    } else if (IS("run", "r") || !strcmp(cmd, "start")) {
        printf("The program is already running.\n");
    } else if (IS("continue", "c")) {
        S.mode = M_CONT;
        S.ntemps = 0;
        return R_RUN;
    } else if (IS("next", "n") || IS("step", "s")) {
        Frame fr[64];
        int nf = frames(fr, 64);
        if (nf == 0) {
            printf("Cannot find bounds of current function\n");
            return R_STAY;
        }
        S.mode = cmd[0] == 's' ? M_STEP : M_NEXT;
        plan_next(fr[0].pc, fr[0].fp, S.mode == M_STEP);
        return R_RUN;
    } else if (IS("finish", "fin")) {
        Frame fr[64];
        int nf = frames(fr, 64);
        int k = S.frame_sel < nf ? S.frame_sel : 0;
        if (nf < 2 || k + 1 >= nf) {
            printf("\"finish\" not meaningful in the outermost frame.\n");
            return R_STAY;
        }
        printf("Run till exit from ");
        print_where("", fr[k].pc, k == 0);
        S.mode = M_FINISH;
        S.ntemps = 0;
        uint64_t rec[2];
        if (mem_read(fr[k].fp, rec, 16))
            temp_add(rec[1], K_RET, rec[0]);
        return R_RUN;
    } else {
        printf("Undefined command: \"%s\".  Try \"help\".\n", cmd);
    }
#undef IS
    return R_STAY;
}

static int repl(bool stopped)
{
    char line[256];
    for (;;) {
        int n = read_command(line, sizeof line);
        if (n == LINE_EDIT_EOF)
            return R_QUIT;
        int r = do_command(line, stopped);
        if (r != R_STAY)
            return r;
    }
}

// ---- 止まったとき（例外の中）----

static void irq_on(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }
static void irq_off(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }

// プログラムを止めて終わる（quit）
static void kill_program(struct trap_frame *f)
{
    S.killed = true;
    remove_all();
    S.ntemps = 0;
    S.nbps = 0;
    app_request_abort(APP_EXITED, 128 + 9, false);
    app_abort_from_exception(&f->elr, APP_EXITED);
}

// 止まった: 場所を出して、コマンドを受ける。進めるなら予定を置いて pc の命令を動かす
static void stop_here(struct trap_frame *f, const char *why, int bpnum)
{
    remove_all();
    S.ntemps = 0;
    S.frame_sel = 0;
    cur_f = f;
    S.in_repl = true;
    irq_on();
    if (why)
        printf("\n%s\n", why);
    const char *file;
    int line;
    bool known = line_of(f->elr, &file, &line);
    uint64_t fn = fn_of(f->elr);
    if (bpnum)
        printf("\nBreakpoint %d, ", bpnum);
    if (bpnum || why || fn != S.last_fn || !known) {
        printf("%s", fn_name(f->elr));
        if (known)
            printf(" at %s:%d", base_name(file), line);
        printf("\n");
    }
    S.last_fn = fn;
    if (known) {
        print_line(file, line);
        S.list_file = file;
        S.list_line = line;
    }
    fflush(stdout);
    int r = repl(true);
    irq_off();
    S.in_repl = false;
    cur_f = nullptr;
    if (r == R_QUIT) {
        kill_program(f);
        return;
    }
    apply();
    step_over(f);
}

// BRK（os/kernel/exception.c）。自分のものなら true
static bool on_brk(struct trap_frame *f)
{
    if (!S.active)
        return false;
    uint32_t imm = (uint32_t)(f->esr & 0xFFFF);
    int c = (int)cpu_id();
    if (imm == IMM_BACK && f->elr == (uint64_t)&slot[c][1]) {
        f->elr = slot_pc[c] + 4;
        return true;
    }
    if (imm != IMM_STOP)
        return false;
    uint64_t pc = f->elr;
    uint32_t orig;
    bool ours = orig_at(pc, &orig);
    if (!ours) {
        // 外したところ（ほかのコアが止めた）なら、もう一度その命令から。違えばアプリの BRK
        return orig != BRK_STOP;
    }
    // ほかのコア（スレッド）は止めない: 元の命令を動かして続ける
    if (c != 0 || app_depth() != S.depth || S.in_repl) {
        run_insn(f, pc, orig);
        return true;
    }
    // 止まるか: ブレークポイント、予定の一時的なもの
    for (int i = 0; i < S.nbps; i++)
        if (S.bps[i].enabled && S.bps[i].addr == pc) {
            Breakpoint *b = &S.bps[i];
            b->hits++;
            int num = b->num;
            if (b->temporary) {
                printf("\nTemporary breakpoint %d, ", num);
                memmove(b, b + 1, (size_t)(S.nbps - i - 1) * sizeof *b);
                S.nbps--;
                S.last_fn = 0;      // 関数の名前を出す
                S.mode = M_CONT;
                stop_here(f, nullptr, 0);
                return true;
            }
            S.mode = M_CONT;
            stop_here(f, nullptr, num);
            return true;
        }
    for (int i = 0; i < S.ntemps; i++) {
        Temp *t = &S.temps[i];
        if (t->addr != pc)
            continue;
        switch (t->kind) {
        case K_LINE:
            if (f->x[29] != t->fp)
                continue;
            S.mode = M_CONT;
            stop_here(f, nullptr, 0);
            return true;
        case K_ENTRY:
            S.mode = M_CONT;
            stop_here(f, nullptr, 0);
            return true;
        case K_ANY:
            S.mode = M_CONT;
            stop_here(f, "Program received Ctrl-C.", 0);
            return true;
        case K_RET:
            if (f->x[29] != t->fp)
                continue;
            if (S.mode == M_FINISH) {
                S.mode = M_CONT;
                S.last_fn = 0;      // 戻った先の関数の名前も出す
                stop_here(f, nullptr, 0);
                return true;
            }
            // next・step で関数から戻った: 呼び出し元の次の行まで
            {
                const char *file;
                int line;
                if (line_of(pc, &file, &line)) {
                    remove_all();
                    plan_next(pc, f->x[29], S.mode == M_STEP);
                    // 呼び出し元の行の残りは同じ行なので飛ばす。戻り先そのものは止まる場所に入れない
                    apply();
                    run_insn(f, pc, orig);
                    return true;
                }
            }
            break;
        }
    }
    run_insn(f, pc, orig);
    return true;
}

// アプリの例外（os/kernel/exception.c）: 止めて調べさせる。戻ったら、いつもの例外の表示とアプリの終わり
static void on_fault(struct trap_frame *f)
{
    if (!S.active || cpu_id() != 0 || app_depth() != S.depth || S.in_repl)
        return;
    int c = 0;
    if (f->elr == (uint64_t)&slot[c][0])
        f->elr = slot_pc[c];        // 元の命令を別の場所で動かしていた
    if (!in_image(f->elr))
        return;
    remove_all();
    S.ntemps = 0;
    S.frame_sel = 0;
    cur_f = f;
    S.in_repl = true;
    irq_on();
    printf("\nProgram received an exception (SIGSEGV).\n");
    print_where("", f->elr, true);
    const char *file;
    int line;
    if (line_of(f->elr, &file, &line)) {
        print_line(file, line);
        S.list_file = file;
        S.list_line = line;
    }
    printf("The program cannot continue; 'quit' or 'continue' ends it.\n");
    fflush(stdout);
    repl(true);
    irq_off();
    S.in_repl = false;
    cur_f = nullptr;
    S.nbps = 0;
}

// Ctrl-C（os/kernel/app.c の app_request_interrupt）: 止める合図だけ
static bool on_interrupt_key(void)
{
    if (!S.active || !S.started || S.in_repl || app_depth() != S.depth)
        return false;
    S.intr_req = true;
    return true;
}

// コア 0 のタイマー割り込み（ロックを持っていないとき）
static void on_irq(struct trap_frame *f)
{
    if (!S.intr_req || S.in_repl || app_depth() != S.depth)
        return;
    S.intr_req = false;
    const char *file;
    int line;
    if (in_image(f->elr) && line_of(f->elr, &file, &line)) {
        S.mode = M_CONT;
        stop_here(f, "Program received Ctrl-C.", 0);
        return;
    }
    // OS の中（printf・sleep など）: 次の行の始まりで止める
    plan_interrupt();
    apply();
}

// ---- 始めと終わり ----

bool debug_session_begin(SlimccImage *img, const char *path)
{
    memset(&S, 0, sizeof S);
    S.img = img;
    S.path = path;
    void *mem;
    size_t size;
    slimcc_image_range(img, &mem, &size);
    S.lo = (uint64_t)mem;
    S.hi = S.lo + size;
    S.depth = app_depth() + 1;
    build_lines();
    nins = 0;
    void *m = slimcc_symbol(img, "main");
    const char *file;
    int line;
    if (m && line_of(fn_first_line((uint64_t)m), &file, &line)) {
        S.list_file = file;
        S.list_line = line;
    }
    printf("mdb: debugging %s (%d lines). 'run' starts it, 'help' shows the commands.\n", path, S.nls);
    S.active = true;
    int r = repl(false);
    if (r == R_QUIT) {
        S.active = false;
        return false;
    }
    S.started = true;
    debug_brk_hook = on_brk;
    debug_fault_hook = on_fault;
    debug_irq_hook = on_irq;
    debug_intr_hook = on_interrupt_key;
    apply();
    return true;
}

void debug_session_end(int status, bool faulted)
{
    debug_brk_hook = nullptr;
    debug_fault_hook = nullptr;
    debug_irq_hook = nullptr;
    debug_intr_hook = nullptr;
    remove_all();
    S.active = false;
    if (S.killed)
        printf("[program killed]\n");
    else if (!faulted)
        printf("[program exited with status %d]\n", status);
    free(S.ls);
    free(S.bps);
    free(S.temps);
    free(ins_addr);
    free(ins_orig);
    ins_addr = nullptr;
    ins_orig = nullptr;
    capins = nins = 0;
    free(src_text);
    free(src_lines);
    src_text = nullptr;
    src_lines = nullptr;
    src_name = nullptr;
    memset(&S, 0, sizeof S);
}
