// QPU のアセンブラ: 命令・レジスタの名前の表と、オペランドの読み取り（2026-12-24 に qpu_asm.c から分けた）。
// 表の出典は qpu_asm.c の頭（VideoCore IV 3D Architecture Reference Guide の Table 2・4・5・11〜14）
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qpu_asm_int.h"

bool qpu_asm_fail(Asm *a, const char *fmt, ...)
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
const Name qpu_add_ops[] = {     // Table 12
    {"nop", 0}, {"fadd", 1}, {"fsub", 2}, {"fmin", 3}, {"fmax", 4}, {"fminabs", 5}, {"fmaxabs", 6},
    {"ftoi", 7}, {"itof", 8}, {"add", 12}, {"sub", 13}, {"shr", 14}, {"asr", 15}, {"ror", 16}, {"shl", 17},
    {"min", 18}, {"max", 19}, {"and", 20}, {"or", 21}, {"xor", 22}, {"not", 23}, {"clz", 24},
    {"v8adds", 30}, {"v8subs", 31}, {NULL, 0}};
const Name qpu_mul_ops[] = {     // Table 13
    {"nop", 0}, {"fmul", 1}, {"mul24", 2}, {"v8muld", 3}, {"v8min", 4}, {"v8max", 5}, {"v8adds", 6}, {"v8subs", 7},
    {NULL, 0}};
const Name qpu_conds[] = {       // Table 2（.ifz など）
    {"ifz", 2}, {"ifnz", 3}, {"ifn", 4}, {"ifnn", 5}, {"ifc", 6}, {"ifnc", 7}, {NULL, 0}};
const Name qpu_br_conds[] = {    // Table 11
    {"allz", 0}, {"allnz", 1}, {"anyz", 2}, {"anynz", 3}, {"alln", 4}, {"allnn", 5}, {"anyn", 6}, {"anynn", 7},
    {"allc", 8}, {"allnc", 9}, {"anyc", 10}, {"anync", 11}, {NULL, 0}};
const Name qpu_sigs[] = {        // Table 4
    {"bkpt", 0}, {"tswitch", 2}, {"thrend", 3}, {"sbwait", 4}, {"sbdone", 5}, {"lthrsw", 6}, {"loadcv", 7},
    {"loadc", 8}, {"ldcend", 9}, {"ldtmu0", 10}, {"ldtmu1", 11}, {"loadam", 12}, {NULL, 0}};

int qpu_asm_lookup(const Name *t, const char *s)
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
bool qpu_asm_word(const char **p, char *buf, size_t cap)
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
bool qpu_asm_number(const char *s, bool *is_float, double *f, long long *i)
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
    if (!qpu_asm_number(s, &fl, &f, &i))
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

bool qpu_asm_src(Asm *a, const char *s, Src *o)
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
            return qpu_asm_fail(a, "no register %s", s);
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
            return qpu_asm_fail(a, "%s is not a small immediate (-16..15, 1.0..128.0, 1/256..1/2); use ldi", s);
        o->kind = OP_IMM;
        o->imm = c;
        return true;
    }
    return qpu_asm_fail(a, "cannot read '%s'", s);
}

bool qpu_asm_dst(Asm *a, const char *s, Dst *o)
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
            return qpu_asm_fail(a, "no register %s", s);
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
    return qpu_asm_fail(a, "cannot write '%s'", s);
}
