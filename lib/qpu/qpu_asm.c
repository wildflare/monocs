// QPU（VideoCore IV）のアセンブラ（2026-12-04）。書き方は monocs_qpu.h の冒頭。
// 命令の形式は VideoCore IV 3D Architecture Reference Guide（Broadcom、VideoCoreIV-AG100-R）の Section 3:
// Figure 3〜7（ALU・小さな即値・分岐・即値の読み込み・セマフォ）、Table 1〜5・10〜14。
// ハードウェアに触らないので、Linux でもそのまま試せる（tools/qpu/test.sh）。
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "monocs_qpu.h"

#define MAX_LABELS 1024

enum { SIG_BKPT = 0, SIG_NONE = 1, SIG_SMALLIMM = 13, SIG_LDI = 14, SIG_BRANCH = 15 };
enum { MUX_RA = 6, MUX_RB = 7 };
#define W_NOP 39
#define R_NOP 39

typedef struct {
    char name[48];
    int pc;
} Label;

typedef struct {
    const char *src;
    int line;
    int pc;
    bool final;                  // 2 回目（ラベルが決まっている）
    Label labels[MAX_LABELS];
    int nlabels;
    uint32_t *out;               // 2 回目に書く（lo, hi の順）
    char err[160];
    // 前の命令が書いた regfile（同じ所をすぐ次で読めない。Section 3「Summary of Instruction Restrictions」）
    int prev_wa, prev_wb;        // 書いた番地（0..31）、なければ -1
} Asm;

static bool fail(Asm *a, const char *fmt, ...)
{
    if (a->err[0])
        return false;
    int n = snprintf(a->err, sizeof a->err, "line %d: ", a->line);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->err + n, sizeof a->err - (size_t)n, fmt, ap);
    va_end(ap);
    return false;
}

// ---- 名前の表 ----
typedef struct { const char *name; int code; } Name;

static const Name add_ops[] = {     // Table 12
    {"nop", 0}, {"fadd", 1}, {"fsub", 2}, {"fmin", 3}, {"fmax", 4}, {"fminabs", 5}, {"fmaxabs", 6},
    {"ftoi", 7}, {"itof", 8}, {"add", 12}, {"sub", 13}, {"shr", 14}, {"asr", 15}, {"ror", 16}, {"shl", 17},
    {"min", 18}, {"max", 19}, {"and", 20}, {"or", 21}, {"xor", 22}, {"not", 23}, {"clz", 24},
    {"v8adds", 30}, {"v8subs", 31}, {NULL, 0}};
static const Name mul_ops[] = {     // Table 13
    {"nop", 0}, {"fmul", 1}, {"mul24", 2}, {"v8muld", 3}, {"v8min", 4}, {"v8max", 5}, {"v8adds", 6}, {"v8subs", 7},
    {NULL, 0}};
static const Name conds[] = {       // Table 2（.ifz など）
    {"ifz", 2}, {"ifnz", 3}, {"ifn", 4}, {"ifnn", 5}, {"ifc", 6}, {"ifnc", 7}, {NULL, 0}};
static const Name br_conds[] = {    // Table 11
    {"allz", 0}, {"allnz", 1}, {"anyz", 2}, {"anynz", 3}, {"alln", 4}, {"allnn", 5}, {"anyn", 6}, {"anynn", 7},
    {"allc", 8}, {"allnc", 9}, {"anyc", 10}, {"anync", 11}, {NULL, 0}};
static const Name sigs[] = {        // Table 4
    {"bkpt", 0}, {"tswitch", 2}, {"thrend", 3}, {"sbwait", 4}, {"sbdone", 5}, {"lthrsw", 6}, {"loadcv", 7},
    {"loadc", 8}, {"ldcend", 9}, {"ldtmu0", 10}, {"ldtmu1", 11}, {"loadam", 12}, {NULL, 0}};

static int lookup(const Name *t, const char *s)
{
    for (; t->name; t++)
        if (!strcmp(t->name, s))
            return t->code;
    return -1;
}

// 読める名前（Table 14）。A・B のどちらで読めるか（-1 は読めない）
typedef struct { const char *name; int a, b; } ReadReg;
static const ReadReg read_regs[] = {
    {"unif", 32, 32}, {"varying", 35, 35}, {"elem_num", 38, -1}, {"qpu_num", -1, 38}, {"nop", 39, 39}, {"-", 39, 39},
    {"x_coord", 41, -1}, {"y_coord", -1, 41}, {"ms_flags", 42, -1}, {"rev_flag", -1, 42},
    {"vpm", 48, 48}, {"vr_busy", 49, -1}, {"vw_busy", -1, 49}, {"vr_wait", 50, -1}, {"vw_wait", -1, 50},
    {"mutex_acq", 51, 51}, {NULL, 0, 0}};
// 書ける名前（Table 14）。r0〜r3・r5 は別に扱う
typedef struct { const char *name; int a, b; } WriteReg;
static const WriteReg write_regs[] = {
    {"r5quad", 37, -1}, {"r5rep", -1, 37}, {"tmu_noswap", 36, 36}, {"host_int", 38, 38}, {"nop", 39, 39}, {"-", 39, 39},
    {"unif_addr", 40, 40}, {"quad_x", 41, -1}, {"quad_y", -1, 41}, {"ms_flags", 42, -1}, {"rev_flag", -1, 42},
    {"tlb_stencil", 43, 43}, {"tlb_z", 44, 44}, {"tlb_colour_ms", 45, 45}, {"tlb_colour_all", 46, 46},
    {"tlb_alpha_mask", 47, 47}, {"vpm", 48, 48}, {"vr_setup", 49, -1}, {"vw_setup", -1, 49}, {"vr_addr", 50, -1},
    {"vw_addr", -1, 50}, {"mutex_rel", 51, 51}, {"sfu_recip", 52, 52}, {"sfu_recipsqrt", 53, 53},
    {"sfu_exp", 54, 54}, {"sfu_log", 55, 55}, {"tmu0_s", 56, 56}, {"tmu0_t", 57, 57}, {"tmu0_r", 58, 58},
    {"tmu0_b", 59, 59}, {"tmu1_s", 60, 60}, {"tmu1_t", 61, 61}, {"tmu1_r", 62, 62}, {"tmu1_b", 63, 63},
    {NULL, 0, 0}};

// ---- 字句 ----
static void skip_sp(const char **p)
{
    while (**p == ' ' || **p == '\t')
        (*p)++;
}

// 名前（英数字・_・.）を読む
static bool read_word(const char **p, char *buf, size_t cap)
{
    skip_sp(p);
    size_t n = 0;
    while (isalnum((unsigned char)**p) || **p == '_' || **p == '.') {
        if (n + 1 < cap)
            buf[n++] = **p;
        (*p)++;
    }
    buf[n] = '\0';
    return n > 0;
}

// ---- オペランド ----
typedef enum { OP_NONE, OP_ACC, OP_READ, OP_IMM } OpKind;
typedef struct {
    OpKind kind;
    int acc;            // OP_ACC: 0..5
    int a, b;           // OP_READ: A・B の番地（-1 は使えない）
    int imm;            // OP_IMM: 小さな即値の符号（Table 5）
} Src;

typedef struct {
    int a, b;           // 書く番地（A 側・B 側。-1 は使えない）
} Dst;

static bool parse_number(const char *s, bool *is_float, double *f, long long *i)
{
    char *end;
    const char *d = s[0] == '-' ? s + 1 : s;
    bool hex = d[0] == '0' && (d[1] == 'x' || d[1] == 'X');
    *is_float = !hex && strpbrk(s, ".eE") != NULL;
    if (*is_float) {
        *f = strtod(s, &end);
        return *end == '\0';
    }
    *i = strtoll(s, &end, 0);
    return *end == '\0' && end != s;
}

// 小さな即値（Table 5）: 整数 -16..15、浮動小数点 1.0〜128.0 と 1/256〜1/2 の 2 のべき乗
static int small_imm(const char *s)
{
    bool fl;
    double f;
    long long i;
    if (!parse_number(s, &fl, &f, &i))
        return -1;
    if (!fl)
        return i >= 0 && i <= 15 ? (int)i : i >= -16 && i < 0 ? (int)(32 + i) : -1;
    for (int k = 0; k < 8; k++)
        if (f == (double)(1 << k))
            return 32 + k;
    for (int k = 0; k < 8; k++)
        if (f == 1.0 / (double)(256 >> k))
            return 40 + k;
    return -1;
}

static bool parse_src(Asm *a, const char *s, Src *o)
{
    memset(o, 0, sizeof *o);
    if (s[0] == 'r' && s[1] >= '0' && s[1] <= '5' && !s[2]) {
        o->kind = OP_ACC;
        o->acc = s[1] - '0';
        return true;
    }
    if ((s[0] == 'r' && (s[1] == 'a' || s[1] == 'b')) && isdigit((unsigned char)s[2])) {
        int n = atoi(s + 2);
        if (n < 0 || n > 31)
            return fail(a, "no register %s", s);
        o->kind = OP_READ;
        o->a = s[1] == 'a' ? n : -1;
        o->b = s[1] == 'b' ? n : -1;
        return true;
    }
    for (const ReadReg *r = read_regs; r->name; r++)
        if (!strcmp(r->name, s)) {
            o->kind = OP_READ;
            o->a = r->a;
            o->b = r->b;
            return true;
        }
    if (isdigit((unsigned char)s[0]) || s[0] == '-' || s[0] == '.') {
        int c = small_imm(s);
        if (c < 0)
            return fail(a, "%s is not a small immediate (-16..15, 1.0..128.0, 1/256..1/2); use ldi", s);
        o->kind = OP_IMM;
        o->imm = c;
        return true;
    }
    return fail(a, "cannot read '%s'", s);
}

static bool parse_dst(Asm *a, const char *s, Dst *o)
{
    if (s[0] == 'r' && s[1] >= '0' && s[1] <= '3' && !s[2]) {
        o->a = o->b = 32 + (s[1] - '0');
        return true;
    }
    if (!strcmp(s, "r5")) {
        o->a = o->b = 37;
        return true;
    }
    if ((s[0] == 'r' && (s[1] == 'a' || s[1] == 'b')) && isdigit((unsigned char)s[2])) {
        int n = atoi(s + 2);
        if (n < 0 || n > 31)
            return fail(a, "no register %s", s);
        o->a = s[1] == 'a' ? n : -1;
        o->b = s[1] == 'b' ? n : -1;
        return true;
    }
    for (const WriteReg *r = write_regs; r->name; r++)
        if (!strcmp(r->name, s)) {
            o->a = r->a;
            o->b = r->b;
            return true;
        }
    return fail(a, "cannot write '%s'", s);
}

// ---- 1 つの命令 ----
typedef struct {
    bool used;
    int op;             // add_ops・mul_ops の番号
    int cond;           // 0..7（ないときは Always = 1）
    bool setf;
    Dst dst;
    Src s1, s2;
} Half;

// "fadd.ifz.setf r0, r1, r2" を読む。mov・nop は呼び出し元で
static bool split_mnemonic(Asm *a, const char *word, char *base, size_t cap, int *cond, bool *setf, int *brc)
{
    const char *dot = strchr(word, '.');
    size_t n = dot ? (size_t)(dot - word) : strlen(word);
    if (n >= cap)
        return fail(a, "unknown instruction '%s'", word);
    memcpy(base, word, n);
    base[n] = '\0';
    *cond = 1;
    *setf = false;
    if (brc)
        *brc = 15;
    while (dot) {
        const char *next = strchr(dot + 1, '.');
        char suf[16];
        size_t m = next ? (size_t)(next - dot - 1) : strlen(dot + 1);
        if (m >= sizeof suf)
            return fail(a, "unknown suffix in '%s'", word);
        memcpy(suf, dot + 1, m);
        suf[m] = '\0';
        int c;
        if (!strcmp(suf, "setf"))
            *setf = true;
        else if ((c = lookup(conds, suf)) >= 0)
            *cond = c;
        else if (!strcmp(suf, "never"))
            *cond = 0;
        else if (brc && (c = lookup(br_conds, suf)) >= 0)
            *brc = c;
        else
            return fail(a, "unknown suffix '.%s'", suf);
        dot = next;
    }
    return true;
}

// オペランドを , で分ける（最大 4）
static int split_ops(char *s, char **ops, int max)
{
    int n = 0;
    char *p = s;
    while (*p && n < max) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        ops[n++] = p;
        char *c = strchr(p, ',');
        char *end = c ? c : p + strlen(p);
        char *t = end;
        while (t > p && (t[-1] == ' ' || t[-1] == '\t'))
            t--;
        *t = '\0';
        if (!c)
            break;
        p = c + 1;
    }
    return n;
}

typedef struct {
    Half add, mul;
    int sig;            // -1 = なし
    int rot;            // mul の結果の回転（"; rot N": 要素 0 が要素 N へ。1〜15、16 は r5 の値）。0 = なし
    int kind;           // 0 ALU、1 ldi、2 分岐、3 セマフォ
    uint32_t imm;       // ldi・分岐
    int sem, sa;
    int br_cond, br_rel;
    char br_label[48];
    int br_raddr;       // reg（-1 なし）
    Dst link;           // 分岐の戻り先を書く所
} Insn;

// "op dst, a, b" の 1 つを読み、add か mul に入れる
static bool parse_alu_part(Asm *a, char *text, Insn *in)
{
    char word[48];
    const char *p = text;
    if (!read_word(&p, word, sizeof word))
        return fail(a, "expected an instruction");
    char base[32];
    int cond;
    bool setf;
    if (!split_mnemonic(a, word, base, sizeof base, &cond, &setf, NULL))
        return false;
    char rest[256];
    snprintf(rest, sizeof rest, "%s", p);
    char *ops[4];
    int n = split_ops(rest, ops, 4);

    // mul の結果のベクトルの回転（"; rot 3"・"; rot r5"。資料の Table 5、小さな即値 48〜63。mul の入力は r0〜r3 だけ）
    if (!strcmp(base, "rot")) {
        if (n != 1)
            return fail(a, "rot takes one operand (1..15 or r5)");
        bool by_r5 = !strcmp(ops[0], "r5");
        int r = by_r5 ? 16 : atoi(ops[0]);
        if (!by_r5 && (r < 1 || r > 15 || strspn(ops[0], "0123456789") != strlen(ops[0])))
            return fail(a, "rot takes 1..15 or r5");
        if (in->rot)
            return fail(a, "two rotations in one instruction");
        in->rot = r;
        return true;
    }
    int sg = lookup(sigs, base);
    if (sg >= 0) {      // 信号だけ（"; thrend"）
        if (n)
            return fail(a, "%s takes no operands", base);
        if (in->sig >= 0)
            return fail(a, "two signals in one instruction");
        in->sig = sg;
        return true;
    }
    if (!strcmp(base, "nop")) {
        if (n)
            return fail(a, "nop takes no operands");
        return true;
    }
    // mov d, s: add の or か、add が使われていれば mul の v8min（どちらも同じ値をそのまま）
    bool is_mov = !strcmp(base, "mov");
    int addop = is_mov ? 21 : lookup(add_ops, base);
    int mulop = is_mov ? 4 : lookup(mul_ops, base);
    bool want_mul = mulop > 0 && (addop < 0 || in->add.used);
    if (!want_mul && addop < 0)
        return fail(a, "unknown instruction '%s'", base);
    Half *h = want_mul ? &in->mul : &in->add;
    if (h->used)
        return fail(a, "two %s operations in one instruction", want_mul ? "mul" : "add");
    bool unary = is_mov || addop == 7 || addop == 8 || addop == 23 || addop == 24;   // ftoi itof not clz
    if (n != (unary ? 2 : 3))
        return fail(a, "%s takes %d operands", base, unary ? 2 : 3);
    h->used = true;
    h->op = want_mul ? mulop : addop;
    h->cond = cond;
    h->setf = setf;
    if (!parse_dst(a, ops[0], &h->dst) || !parse_src(a, ops[1], &h->s1) || !parse_src(a, ops[2 - unary], &h->s2))
        return false;
    return true;
}

// 入力の読み出しを A・B に割り当て、mux を決める
static bool assign_reads(Asm *a, Insn *in, int *raddr_a, int *raddr_b, int mux[4], bool *small)
{
    Src *srcs[4] = {&in->add.s1, &in->add.s2, &in->mul.s1, &in->mul.s2};
    bool used[4] = {in->add.used, in->add.used, in->mul.used, in->mul.used};
    int ra = -1, rb = -1;
    *small = false;
    // 小さな即値は B を使う
    for (int i = 0; i < 4; i++)
        if (used[i] && srcs[i]->kind == OP_IMM) {
            if (rb >= 0 && rb != srcs[i]->imm)
                return fail(a, "two different small immediates in one instruction");
            rb = srcs[i]->imm;
            *small = true;
        }
    // A だけ・B だけのものを先に、両方使えるものは空いている方（同じ値なら共有）
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < 4; i++) {
            if (!used[i] || srcs[i]->kind != OP_READ)
                continue;
            Src *s = srcs[i];
            bool both = s->a >= 0 && s->b >= 0;
            if ((pass == 0) == both)
                continue;
            if (s->a >= 0 && (ra < 0 || ra == s->a) && !(s->b >= 0 && !*small && rb == s->b)) {
                ra = s->a;
                mux[i] = MUX_RA;
            } else if (s->b >= 0 && !*small && (rb < 0 || rb == s->b)) {
                rb = s->b;
                mux[i] = MUX_RB;
            } else if (s->a >= 0 && (ra < 0 || ra == s->a)) {
                ra = s->a;
                mux[i] = MUX_RA;
            } else {
                return fail(a, "too many register file reads in one instruction (one from A and one from B)");
            }
        }
    for (int i = 0; i < 4; i++) {
        if (!used[i])
            mux[i] = 0;
        else if (srcs[i]->kind == OP_ACC)
            mux[i] = srcs[i]->acc;
        else if (srcs[i]->kind == OP_IMM)
            mux[i] = MUX_RB;
    }
    *raddr_a = ra < 0 ? R_NOP : ra;
    *raddr_b = rb < 0 ? R_NOP : rb;
    return true;
}

// 書く先から ws を決める（ws 0: add → A、mul → B。ws 1: add → B、mul → A）
static bool choose_ws(Asm *a, const Dst *add, const Dst *mul, int *ws, int *wa, int *wm)
{
    Dst none = {W_NOP, W_NOP};
    if (!add)
        add = &none;
    if (!mul)
        mul = &none;
    for (int w = 0; w < 2; w++) {
        int x = w ? add->b : add->a, y = w ? mul->a : mul->b;
        if (x >= 0 && y >= 0) {
            *ws = w;
            *wa = x;
            *wm = y;
            return true;
        }
    }
    return fail(a, "the add and mul results cannot be written to these registers together (ws)");
}

static void emit(Asm *a, uint32_t lo, uint32_t hi)
{
    if (a->final) {
        a->out[a->pc * 2] = lo;
        a->out[a->pc * 2 + 1] = hi;
    }
    a->pc++;
}

static int label_pc(Asm *a, const char *name)
{
    for (int i = 0; i < a->nlabels; i++)
        if (!strcmp(a->labels[i].name, name))
            return a->labels[i].pc;
    return -1;
}

// regfile の書き込みのすぐ後の読み出しを調べる（1 回目だけ）
static bool check_hazard(Asm *a, int ra, int rb, int wa_file_a, int wa_file_b)
{
    if (!a->final) {
        if ((ra < 32 && ra == a->prev_wa) || (rb < 32 && rb == a->prev_wb))
            return fail(a, "reads r%c%d, which the previous instruction wrote (a register file needs one instruction in between)",
                        ra < 32 && ra == a->prev_wa ? 'a' : 'b', ra < 32 && ra == a->prev_wa ? ra : rb);
    }
    a->prev_wa = wa_file_a;
    a->prev_wb = wa_file_b;
    return true;
}

static bool encode(Asm *a, Insn *in)
{
    int ws = 0, wa = W_NOP, wm = W_NOP;
    if (in->kind == 1) {        // ldi
        if (!choose_ws(a, &in->add.dst, NULL, &ws, &wa, &wm))
            return false;
        uint32_t hi = (uint32_t)SIG_LDI << 28 | (uint32_t)in->add.cond << 17 | (uint32_t)in->add.setf << 13 |
                      (uint32_t)ws << 12 | (uint32_t)wa << 6 | (uint32_t)wm;
        if (!check_hazard(a, R_NOP, R_NOP, ws ? -1 : (wa < 32 ? wa : -1), ws ? (wa < 32 ? wa : -1) : -1))
            return false;
        emit(a, in->imm, hi);
        return true;
    }
    if (in->kind == 3) {        // セマフォ（Figure 6）: 59:57 = 100
        uint32_t hi = (uint32_t)SIG_LDI << 28 | 4u << 25 | (uint32_t)W_NOP << 6 | W_NOP;
        check_hazard(a, R_NOP, R_NOP, -1, -1);
        emit(a, (uint32_t)in->sa << 4 | (uint32_t)in->sem, hi);
        return true;
    }
    if (in->kind == 2) {        // 分岐（Figure 7）
        if (!choose_ws(a, &in->link, NULL, &ws, &wa, &wm))
            return false;
        int32_t imm = 0;
        if (in->br_label[0]) {
            int t = label_pc(a, in->br_label);
            if (t < 0 && a->final)
                return fail(a, "no label '%s'", in->br_label);
            // 飛び先は PC + 4（4 命令先 = 遅延の 3 命令の後）からの相対（Table 10 の rel）
            imm = (int32_t)(t - (a->pc + 4)) * 8;
        }
        uint32_t hi = (uint32_t)SIG_BRANCH << 28 | (uint32_t)in->br_cond << 20 | 1u << 19 |
                      (uint32_t)(in->br_raddr >= 0) << 18 | (uint32_t)(in->br_raddr >= 0 ? in->br_raddr : 0) << 13 |
                      (uint32_t)ws << 12 | (uint32_t)wa << 6 | (uint32_t)wm;
        if (!check_hazard(a, in->br_raddr >= 0 ? in->br_raddr : R_NOP, R_NOP, -1, -1))
            return false;
        emit(a, (uint32_t)imm, hi);
        return true;
    }
    // ALU
    int raddr_a, raddr_b, mux[4];
    bool small;
    if (!assign_reads(a, in, &raddr_a, &raddr_b, mux, &small))
        return false;
    int sig = in->sig >= 0 ? in->sig : SIG_NONE;
    if (in->rot) {
        if (!in->mul.used || in->mul.s1.kind != OP_ACC || in->mul.s2.kind != OP_ACC || in->mul.s1.acc > 3 ||
            in->mul.s2.acc > 3)
            return fail(a, "rot needs a mul operation that reads only r0..r3");
        if (small || raddr_b != R_NOP)
            return fail(a, "rot uses the B read slot (no small immediate or rb read in the same instruction)");
        raddr_b = 48 + (in->rot & 15);
        small = true;
    }
    if (small) {
        if (in->sig >= 0)
            return fail(a, "a signal cannot be used with a small immediate");
        sig = SIG_SMALLIMM;
    }
    if (!choose_ws(a, in->add.used ? &in->add.dst : NULL, in->mul.used ? &in->mul.dst : NULL, &ws, &wa, &wm))
        return false;
    bool setf = in->add.setf || in->mul.setf;
    if (in->mul.setf && in->add.used && in->add.op != 0)
        return fail(a, ".setf on the mul operation needs the add side to be a nop");
    int cond_add = in->add.used ? in->add.cond : 0, cond_mul = in->mul.used ? in->mul.cond : 0;
    uint32_t hi = (uint32_t)sig << 28 | (uint32_t)cond_add << 17 | (uint32_t)cond_mul << 14 | (uint32_t)setf << 13 |
                  (uint32_t)ws << 12 | (uint32_t)wa << 6 | (uint32_t)wm;
    uint32_t lo = (uint32_t)(in->mul.used ? in->mul.op : 0) << 29 | (uint32_t)(in->add.used ? in->add.op : 0) << 24 |
                  (uint32_t)raddr_a << 18 | (uint32_t)raddr_b << 12 | (uint32_t)mux[0] << 9 | (uint32_t)mux[1] << 6 |
                  (uint32_t)mux[2] << 3 | (uint32_t)mux[3];
    // regfile の書き込み: ws 0 なら add → A・mul → B
    int file_a = -1, file_b = -1;
    int to_a = ws ? wm : wa, to_b = ws ? wa : wm;
    if (to_a < 32)
        file_a = to_a;
    if (to_b < 32)
        file_b = to_b;
    if (!check_hazard(a, raddr_a, small ? R_NOP : raddr_b, file_a, file_b))
        return false;
    emit(a, lo, hi);
    return true;
}

// 1 行（注釈を除いた後）
static bool assemble_line(Asm *a, char *line)
{
    char *p = line;
    // ラベル
    for (;;) {
        while (*p == ' ' || *p == '\t')
            p++;
        char *c = p;
        while (isalnum((unsigned char)*c) || *c == '_' || *c == '.')
            c++;
        if (*c != ':' || c == p)
            break;
        *c = '\0';
        if (!a->final) {
            if (label_pc(a, p) >= 0)
                return fail(a, "label '%s' is defined twice", p);
            if (a->nlabels >= MAX_LABELS || strlen(p) >= sizeof a->labels[0].name)
                return fail(a, "too many labels or the name is too long");
            snprintf(a->labels[a->nlabels].name, sizeof a->labels[0].name, "%s", p);
            a->labels[a->nlabels++].pc = a->pc;
        }
        p = c + 1;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return true;

    Insn in;
    memset(&in, 0, sizeof in);
    in.sig = -1;
    in.br_raddr = -1;
    in.add.cond = in.mul.cond = 1;
    in.add.dst.a = in.add.dst.b = W_NOP;
    in.link.a = in.link.b = W_NOP;

    const char *q = p;
    char word[48];
    read_word(&q, word, sizeof word);
    char base[32];
    int cond, brc;
    bool setf;
    if (!split_mnemonic(a, word, base, sizeof base, &cond, &setf, &brc))
        return false;
    char rest[256];
    snprintf(rest, sizeof rest, "%s", q);
    char *ops[4];

    if (!strcmp(base, "ldi")) {
        int n = split_ops(rest, ops, 4);
        if (n != 2)
            return fail(a, "ldi takes 2 operands (ldi DST, VALUE)");
        in.kind = 1;
        in.add.cond = cond;
        in.add.setf = setf;
        if (!parse_dst(a, ops[0], &in.add.dst))
            return false;
        bool fl;
        double f;
        long long i;
        if (!parse_number(ops[1], &fl, &f, &i))
            return fail(a, "'%s' is not a number", ops[1]);
        if (fl) {
            float x = (float)f;
            memcpy(&in.imm, &x, 4);
        } else {
            if (i < -2147483648LL || i > 0xFFFFFFFFLL)
                return fail(a, "%s does not fit in 32 bits", ops[1]);
            in.imm = (uint32_t)i;
        }
        return encode(a, &in);
    }
    if (!strcmp(base, "sacq") || !strcmp(base, "srel")) {
        int n = split_ops(rest, ops, 4);
        char *e;
        long v = n == 1 ? strtol(ops[0], &e, 0) : -1;
        if (n != 1 || *e || v < 0 || v > 15)
            return fail(a, "%s takes a semaphore number 0..15", base);
        in.kind = 3;
        in.sem = (int)v;
        in.sa = base[1] == 'a';     // sacq は減らす（sa 1）
        return encode(a, &in);
    }
    if (!strcmp(base, "brr")) {
        // brr[.cond] [LINK,] LABEL   か   brr[.cond] [LINK,] raN（その番地 + 相対）は扱わない
        int n = split_ops(rest, ops, 4);
        if (n < 1 || n > 2)
            return fail(a, "brr takes [LINK,] LABEL");
        in.kind = 2;
        in.br_cond = brc;
        in.br_rel = 1;
        if (n == 2 && !parse_dst(a, ops[0], &in.link))
            return false;
        snprintf(in.br_label, sizeof in.br_label, "%s", ops[n - 1]);
        return encode(a, &in);
    }

    // ALU の命令: "add ...; fmul ...; thrend" のように ; で並べる
    char *part = p;
    while (part) {
        char *semi = strchr(part, ';');
        if (semi)
            *semi = '\0';
        char *t = part;
        while (*t == ' ' || *t == '\t')
            t++;
        if (*t && !parse_alu_part(a, t, &in))
            return false;
        part = semi ? semi + 1 : NULL;
    }
    return encode(a, &in);
}

static bool pass(Asm *a)
{
    a->pc = 0;
    a->line = 0;
    a->prev_wa = a->prev_wb = -1;
    const char *s = a->src;
    char buf[512];
    while (*s) {
        const char *e = strchr(s, '\n');
        size_t n = e ? (size_t)(e - s) : strlen(s);
        a->line++;
        if (n >= sizeof buf)
            return fail(a, "line too long");
        memcpy(buf, s, n);
        buf[n] = '\0';
        // 注釈: # と //
        char *c = strchr(buf, '#');
        if (c)
            *c = '\0';
        c = strstr(buf, "//");
        if (c)
            *c = '\0';
        for (char *t = buf; *t; t++)
            if (*t == '\r')
                *t = ' ';
        if (!assemble_line(a, buf))
            return false;
        s += n + (e ? 1 : 0);
    }
    return true;
}

// src を組み立てる。成功なら命令の数（out は 2 × 数の uint32、malloc したもの）、失敗は -1 と err
int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen)
{
    Asm *a = calloc(1, sizeof(Asm));
    if (!a) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    a->src = src;
    int n = -1;
    if (pass(a)) {
        int count = a->pc;
        a->out = malloc(sizeof(uint32_t) * 2 * (size_t)(count ? count : 1));
        a->final = true;
        if (a->out && pass(a)) {
            n = count;
            *out = a->out;
            a->out = NULL;
        }
        free(a->out);
    }
    if (n < 0)
        snprintf(err, errlen, "%s", a->err[0] ? a->err : "out of memory");
    free(a);
    return n;
}
