// QPU のアセンブラの中だけの宣言: qpu_asm.c（命令を読んで機械語に）・qpu_asm_opnd.c（名前の表、オペランド）。
// cc/ の中のコンパイラと /usr/lib/qpu が同じものを使う（cc/qpu_asm.c・cc/qpu_asm_opnd.c が読み込む）
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

// 誤りの文を覚えて false を返す（最初の 1 つだけ）
bool qpu_asm_fail(Asm *a, const char *fmt, ...);

// ---- 名前の表 ----
typedef struct { const char *name; int code; } Name;
extern const Name qpu_add_ops[], qpu_mul_ops[], qpu_conds[], qpu_br_conds[], qpu_sigs[];
int qpu_asm_lookup(const Name *t, const char *s);      // なければ -1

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

bool qpu_asm_word(const char **p, char *buf, size_t cap);          // 名前（英数字・_・.）を読む
bool qpu_asm_number(const char *s, bool *is_float, double *f, long long *i);
bool qpu_asm_src(Asm *a, const char *s, Src *o);
bool qpu_asm_dst(Asm *a, const char *s, Dst *o);
