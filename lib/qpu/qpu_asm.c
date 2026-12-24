// QPU（VideoCore IV）のアセンブラ（2026-12-04）。書き方は monocs_qpu.h の冒頭。
// 命令の形式は VideoCore IV 3D Architecture Reference Guide（Broadcom、VideoCoreIV-AG100-R）の Section 3:
// Figure 3〜7（ALU・小さな即値・分岐・即値の読み込み・セマフォ）、Table 1〜5・10〜14。
// 名前の表とオペランドの読み取りは qpu_asm_opnd.c。
// ハードウェアに触らないので、Linux でもそのまま試せる（tools/qpu/test.sh）。
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "monocs_qpu.h"
#include "qpu_asm_int.h"

// ---- 1 つの命令 ----
typedef struct {
    bool used;
    int op;             // qpu_add_ops・qpu_mul_ops の番号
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
        return qpu_asm_fail(a, "unknown instruction '%s'", word);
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
            return qpu_asm_fail(a, "unknown suffix in '%s'", word);
        memcpy(suf, dot + 1, m);
        suf[m] = '\0';
        int c;
        if (!strcmp(suf, "setf"))
            *setf = true;
        else if ((c = qpu_asm_lookup(qpu_conds, suf)) >= 0)
            *cond = c;
        else if (!strcmp(suf, "never"))
            *cond = 0;
        else if (brc && (c = qpu_asm_lookup(qpu_br_conds, suf)) >= 0)
            *brc = c;
        else
            return qpu_asm_fail(a, "unknown suffix '.%s'", suf);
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
} Insn;     // ALU の命令。ldi・分岐・セマフォは 1 行に 1 つだけなので、読んだところですぐ組み立てる

// "op dst, a, b" の 1 つを読み、add か mul に入れる
static bool parse_alu_part(Asm *a, char *text, Insn *in)
{
    char word[48];
    const char *p = text;
    if (!qpu_asm_word(&p, word, sizeof word))
        return qpu_asm_fail(a, "expected an instruction");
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
            return qpu_asm_fail(a, "rot takes one operand (1..15 or r5)");
        bool by_r5 = !strcmp(ops[0], "r5");
        int r = by_r5 ? 16 : atoi(ops[0]);
        if (!by_r5 && (r < 1 || r > 15 || strspn(ops[0], "0123456789") != strlen(ops[0])))
            return qpu_asm_fail(a, "rot takes 1..15 or r5");
        if (in->rot)
            return qpu_asm_fail(a, "two rotations in one instruction");
        in->rot = r;
        return true;
    }
    int sg = qpu_asm_lookup(qpu_sigs, base);
    if (sg >= 0) {      // 信号だけ（"; thrend"）
        if (n)
            return qpu_asm_fail(a, "%s takes no operands", base);
        if (in->sig >= 0)
            return qpu_asm_fail(a, "two signals in one instruction");
        in->sig = sg;
        return true;
    }
    if (!strcmp(base, "nop")) {
        if (n)
            return qpu_asm_fail(a, "nop takes no operands");
        return true;
    }
    // mov d, s: add の or か、add が使われていれば mul の v8min（どちらも同じ値をそのまま）
    bool is_mov = !strcmp(base, "mov");
    int addop = is_mov ? 21 : qpu_asm_lookup(qpu_add_ops, base);
    int mulop = is_mov ? 4 : qpu_asm_lookup(qpu_mul_ops, base);
    bool want_mul = mulop > 0 && (addop < 0 || in->add.used);
    if (!want_mul && addop < 0)
        return qpu_asm_fail(a, "unknown instruction '%s'", base);
    Half *h = want_mul ? &in->mul : &in->add;
    if (h->used)
        return qpu_asm_fail(a, "two %s operations in one instruction", want_mul ? "mul" : "add");
    bool unary = is_mov || addop == 7 || addop == 8 || addop == 23 || addop == 24;   // ftoi itof not clz
    if (n != (unary ? 2 : 3))
        return qpu_asm_fail(a, "%s takes %d operands", base, unary ? 2 : 3);
    h->used = true;
    h->op = want_mul ? mulop : addop;
    h->cond = cond;
    h->setf = setf;
    if (!qpu_asm_dst(a, ops[0], &h->dst) || !qpu_asm_src(a, ops[1], &h->s1) || !qpu_asm_src(a, ops[2 - unary], &h->s2))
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
                return qpu_asm_fail(a, "two different small immediates in one instruction");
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
                return qpu_asm_fail(a, "too many register file reads in one instruction (one from A and one from B)");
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
    return qpu_asm_fail(a, "the add and mul results cannot be written to these registers together (ws)");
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
            return qpu_asm_fail(a, "reads r%c%d, which the previous instruction wrote (a register file needs one instruction in between)",
                        ra < 32 && ra == a->prev_wa ? 'a' : 'b', ra < 32 && ra == a->prev_wa ? ra : rb);
    }
    a->prev_wa = wa_file_a;
    a->prev_wb = wa_file_b;
    return true;
}

// 命令の上の語の、どの形にも共通の所（信号・条件・setf・書く先）
static uint32_t high_word(int sig, int cond_add, int cond_mul, bool setf, int ws, int wa, int wm)
{
    return (uint32_t)sig << 28 | (uint32_t)cond_add << 17 | (uint32_t)cond_mul << 14 | (uint32_t)setf << 13 |
           (uint32_t)ws << 12 | (uint32_t)wa << 6 | (uint32_t)wm;
}

static bool encode_alu(Asm *a, Insn *in)
{
    int raddr_a, raddr_b, mux[4], ws, wa, wm;
    bool small;
    if (!assign_reads(a, in, &raddr_a, &raddr_b, mux, &small))
        return false;
    int sig = in->sig >= 0 ? in->sig : SIG_NONE;
    if (in->rot) {
        if (!in->mul.used || in->mul.s1.kind != OP_ACC || in->mul.s2.kind != OP_ACC || in->mul.s1.acc > 3 ||
            in->mul.s2.acc > 3)
            return qpu_asm_fail(a, "rot needs a mul operation that reads only r0..r3");
        if (small || raddr_b != R_NOP)
            return qpu_asm_fail(a, "rot uses the B read slot (no small immediate or rb read in the same instruction)");
        raddr_b = 48 + (in->rot & 15);
        small = true;
    }
    if (small) {
        if (in->sig >= 0)
            return qpu_asm_fail(a, "a signal cannot be used with a small immediate");
        sig = SIG_SMALLIMM;
    }
    if (!choose_ws(a, in->add.used ? &in->add.dst : NULL, in->mul.used ? &in->mul.dst : NULL, &ws, &wa, &wm))
        return false;
    if (in->mul.setf && in->add.used && in->add.op != 0)
        return qpu_asm_fail(a, ".setf on the mul operation needs the add side to be a nop");
    uint32_t hi = high_word(sig, in->add.used ? in->add.cond : 0, in->mul.used ? in->mul.cond : 0,
                            in->add.setf || in->mul.setf, ws, wa, wm);
    uint32_t lo = (uint32_t)(in->mul.used ? in->mul.op : 0) << 29 | (uint32_t)(in->add.used ? in->add.op : 0) << 24 |
                  (uint32_t)raddr_a << 18 | (uint32_t)raddr_b << 12 | (uint32_t)mux[0] << 9 | (uint32_t)mux[1] << 6 |
                  (uint32_t)mux[2] << 3 | (uint32_t)mux[3];
    // regfile の書き込み: ws 0 なら add → A・mul → B
    int to_a = ws ? wm : wa, to_b = ws ? wa : wm;
    if (!check_hazard(a, raddr_a, small ? R_NOP : raddr_b, to_a < 32 ? to_a : -1, to_b < 32 ? to_b : -1))
        return false;
    emit(a, lo, hi);
    return true;
}

// ldi DST, VALUE（Figure 5）
static bool line_ldi(Asm *a, char **ops, int n, int cond, bool setf)
{
    if (n != 2)
        return qpu_asm_fail(a, "ldi takes 2 operands (ldi DST, VALUE)");
    Dst dst;
    if (!qpu_asm_dst(a, ops[0], &dst))
        return false;
    bool fl;
    double f;
    long long i;
    uint32_t imm;
    if (!qpu_asm_number(ops[1], &fl, &f, &i))
        return qpu_asm_fail(a, "'%s' is not a number", ops[1]);
    if (fl) {
        float x = (float)f;
        memcpy(&imm, &x, 4);
    } else {
        if (i < -2147483648LL || i > 0xFFFFFFFFLL)
            return qpu_asm_fail(a, "%s does not fit in 32 bits", ops[1]);
        imm = (uint32_t)i;
    }
    int ws, wa, wm;
    if (!choose_ws(a, &dst, NULL, &ws, &wa, &wm))
        return false;
    int file = wa < 32 ? wa : -1;       // 書く regfile（ws 0 なら A）
    if (!check_hazard(a, R_NOP, R_NOP, ws ? -1 : file, ws ? file : -1))
        return false;
    emit(a, imm, high_word(SIG_LDI, cond, 0, setf, ws, wa, wm));
    return true;
}

// sacq・srel N: セマフォ（Figure 6。59:57 = 100）
static bool line_semaphore(Asm *a, const char *base, char **ops, int n)
{
    char *e;
    long v = n == 1 ? strtol(ops[0], &e, 0) : -1;
    if (n != 1 || *e || v < 0 || v > 15)
        return qpu_asm_fail(a, "%s takes a semaphore number 0..15", base);
    uint32_t dec = base[1] == 'a';      // sacq は減らす（sa 1）
    check_hazard(a, R_NOP, R_NOP, -1, -1);
    emit(a, dec << 4 | (uint32_t)v, high_word(SIG_LDI, 0, 0, false, 0, W_NOP, W_NOP) | 4u << 25);
    return true;
}

// brr[.cond] [LINK,] LABEL（Figure 7。相対の分岐だけ）
static bool line_branch(Asm *a, char **ops, int n, int cond)
{
    if (n < 1 || n > 2)
        return qpu_asm_fail(a, "brr takes [LINK,] LABEL");
    Dst link = {W_NOP, W_NOP};
    if (n == 2 && !qpu_asm_dst(a, ops[0], &link))
        return false;
    int ws, wa, wm;
    if (!choose_ws(a, &link, NULL, &ws, &wa, &wm))
        return false;
    int t = label_pc(a, ops[n - 1]);
    if (t < 0 && a->final)
        return qpu_asm_fail(a, "no label '%s'", ops[n - 1]);
    if (!check_hazard(a, R_NOP, R_NOP, -1, -1))
        return false;
    // 飛び先は PC + 4（4 命令先 = 遅延の 3 命令の後）からの相対（Table 10 の rel = ビット 19）
    int32_t imm = (int32_t)(t - (a->pc + 4)) * 8;
    emit(a, (uint32_t)imm, high_word(SIG_BRANCH, 0, 0, false, ws, wa, wm) | (uint32_t)cond << 20 | 1u << 19);
    return true;
}

// ALU の命令: "add ...; fmul ...; thrend" のように ; で並べる
static bool line_alu(Asm *a, char *text)
{
    Insn in;
    memset(&in, 0, sizeof in);
    in.sig = -1;
    while (text) {
        char *semi = strchr(text, ';');
        if (semi)
            *semi = '\0';
        while (*text == ' ' || *text == '\t')
            text++;
        if (*text && !parse_alu_part(a, text, &in))
            return false;
        text = semi ? semi + 1 : NULL;
    }
    return encode_alu(a, &in);
}

// 行の頭のラベル（いくつでも）を覚え、残りの始めを *line に
static bool take_labels(Asm *a, char **line)
{
    char *p = *line;
    for (;;) {
        while (*p == ' ' || *p == '\t')
            p++;
        *line = p;
        char *c = p;
        while (isalnum((unsigned char)*c) || *c == '_' || *c == '.')
            c++;
        if (*c != ':' || c == p)
            return true;
        *c = '\0';
        if (!a->final) {
            if (label_pc(a, p) >= 0)
                return qpu_asm_fail(a, "label '%s' is defined twice", p);
            if (a->nlabels >= MAX_LABELS || strlen(p) >= sizeof a->labels[0].name)
                return qpu_asm_fail(a, "too many labels or the name is too long");
            strcpy(a->labels[a->nlabels].name, p);
            a->labels[a->nlabels++].pc = a->pc;
        }
        p = c + 1;
    }
}

// 1 行（注釈を除いた後）
static bool assemble_line(Asm *a, char *line)
{
    if (!take_labels(a, &line))
        return false;
    if (!*line)
        return true;

    const char *q = line;
    char word[48], base[32];
    int cond, brc;
    bool setf;
    qpu_asm_word(&q, word, sizeof word);
    if (!split_mnemonic(a, word, base, sizeof base, &cond, &setf, &brc))
        return false;
    char rest[256];
    snprintf(rest, sizeof rest, "%s", q);
    char *ops[4];
    if (!strcmp(base, "ldi"))
        return line_ldi(a, ops, split_ops(rest, ops, 4), cond, setf);
    if (!strcmp(base, "sacq") || !strcmp(base, "srel"))
        return line_semaphore(a, base, ops, split_ops(rest, ops, 4));
    if (!strcmp(base, "brr"))
        return line_branch(a, ops, split_ops(rest, ops, 4), brc);
    return line_alu(a, line);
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
            return qpu_asm_fail(a, "line too long");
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
