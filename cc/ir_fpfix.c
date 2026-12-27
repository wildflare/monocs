// 中間表現: 呼び出しの結果・return する値・引数を、v0〜v7 のまま使う（浮動小数点。2026-12-23）

#include "ir_int.h"

//
// v0〜v7 を割り当てに使わない関数（ir_low_fp_ok。インラインアセンブリ・構造体の引数のあるもの）では、呼び出しの結果は fmov d16, d0 で写し、return する値・最初の引数は
// fmov d0, d16 で戻していた。A53 では fmov も待ちになり、呼び出しの結果を次の計算に使う形（数式の読み取りなど）では
// それがつながって積もる。割り当ての後で、値が生きている間に v0 を壊すものが間になければ、v0 に置き直す。
// 引数は、v0〜v7 を壊すものが関数の中に 1 つもないときだけ、入ってきたレジスタのまま使う。
//
#define IR_V0 32    // v0 の番号（浮動小数点のレジスタは 32 + 番号）

// v0〜v7 を（暗に）読み書きするかもしれない命令
static bool ir_touches_v0(IrInst *in) {
  switch (in->op) {
  case IR_PARAM: case IR_CALL: case IR_RET: case IR_MEMZERO: case IR_MEMCPY: case IR_PARAM_STRUCT:
  case IR_ASM: case IR_ASMOUT: case IR_CAS: case IR_XCHG: case IR_ALLOCA: case IR_X1:
    return true;
  case IR_FSQRT:
    return !in->sqrt_nonneg;    // 負の数では sqrt を呼ぶ
  default:
    return false;
  }
}

// v0 に置いてよい種類の値か（1 か所で決まり、レジスタにあって、区間が 1 つ）
static bool ir_v0_value(IrInst *v) {
  return v->fp && v->reg && v->nrng == 1 && !v->cross_call && v->op != IR_PHI && v->op != IR_COPY &&
         v->op != IR_PARAM && (v->op != IR_CALL || (v->size && !v->ty)) && v->op != IR_X1;
}

// in が v を v0 に置いて使う命令（return する値、v0 で渡す引数）か
static bool ir_wants_v0(IrInst *in, IrInst *v) {
  if (in->op == IR_RET)
    return in->a == v && !in->ty && !in->nargs;
  if (in->op != IR_CALL)
    return false;
  int n = 0;
  bool ok = false;
  for (int k = 0; k < in->nargs; k++)
    if (in->args[k] == v) {
      n++;
      ok = in->argregs[k] == 0 && !(in->argtys && in->argtys[k]);
    }
  return n == 1 && ok;
}

// def の値を v0 に置けるか: 同じブロックの中で終わり、間に v0 を使うものがない
static bool ir_v0_fits(IrInst *def) {
  for (IrInst *in = def->next; in; in = in->next) {
    if (in->pos >= def->end)      // 最後に使う命令
      return in->pos == def->end && (ir_touches_v0(in) ? ir_wants_v0(in, def) : true) &&
             (def->op == IR_CALL || ir_wants_v0(in, def));
    if (ir_touches_v0(in))
      return false;
  }
  return false;
}

void ir_keep_fp_args(void) {
  if (ir_low_fp_ok())
    return;     // 割り当ての中で、もう考えてある（ir_fixed_hints）
  bool any = false, fpval = false;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next) {
      fpval |= in->fp;
      if (in->op == IR_RET ? in->nargs || in->ty : in->op != IR_PARAM && ir_touches_v0(in))
        any = true;
    }
  if (!fpval)
    return;
  int busy = -1;    // v0 に置いた値の終わり
  if (!any)
    for (IrInst *in = ir_order[0]->first; in; in = in->next)
      if (in->op == IR_PARAM && in->fp && in->reg && in->imm >= 0 && in->imm < 8) {
        in->reg = IR_V0 + (int)in->imm;
        if (in->imm == 0)
          busy = in->end;
      }
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (ir_v0_value(in) && in->start >= busy && ir_v0_fits(in)) {
        in->reg = IR_V0;
        busy = in->end;
      }
}
