// 中間表現: if の後の小数の計算を、if の前に寄せる（前の計算と重ねて並べ替えられるように。ir_presched.c）

#include "ir_int.h"

#define HJ_REGION 12      // if の中のブロックの数の上限

// 合流 J の前の if の中（J の直接の支配ブロック D から J まで）のブロックを集める。J を必ず通り、ループがなければその数、
// そうでなければ -1
static int hj_region(IrBlock *D, IrBlock *J, IrBlock **r) {
  int n = 0;
  for (int i = -1; i < n; i++) {
    IrBlock *b = i < 0 ? D : r[i];
    if (b->nsucc == 0 || (i < 0 && b->last->op != IR_CBR))
      return -1;            // 途中で抜ける
    for (int k = 0; k < b->nsucc; k++) {
      IrBlock *s = b->succ[k];
      if (s == J)
        continue;
      if (s->rpo <= b->rpo || !ir_dominates(D, s) || s->rpo > J->rpo)
        return -1;
      bool seen = false;
      for (int m = 0; m < n && !seen; m++)
        seen = r[m] == s;
      if (seen)
        continue;
      if (n == HJ_REGION)
        return -1;
      r[n++] = s;
    }
  }
  return n;
}

// 丸めモードを変えうるもの（fesetround の呼び出しなど）。小数の計算は、これをまたいで動かさない
static bool hj_barrier(IrInst *in) { return in->op == IR_CALL || in->op == IR_ASM || in->op == IR_ASMOUT; }

// 読み出し ld が、if の中（と、合流の頭からそこまで）の書き込みの前でも同じ値か
static bool hj_load_ok(IrInst *ld, IrBlock **r, int n, IrBlock *J) {
  if (ld->vol || ld->acq || (ld->fp && ld->fsz == VEC_FSZ))
    return false;
  for (int i = 0; i <= n; i++)
    for (IrInst *in = (i < n ? r[i] : J)->first; in && in != ld; in = in->next)
      switch (in->op) {
      case IR_STORE:
        if (ir_may_alias(in, ld))
          return false;
        break;
      case IR_CALL: case IR_MEMZERO: case IR_MEMCPY: case IR_VST: case IR_ASM: case IR_ASMOUT:
      case IR_PARAM_STRUCT: case IR_CAS: case IR_XCHG:
        return false;
      case IR_LOAD:
        if (in->acq)
          return false;
        break;
      default:
        break;
      }
  return true;
}

// if の合流の後で必ず通る小数の計算を、if の前に寄せる（2026-12-23）:
//   A の計算; if (a > 0) { … } B の計算; if (b > 0) { … }   →   A と B の計算; if (a > 0) { … } if (b > 0) { … }
// 小数の計算は待ちが長い（1 つ 4 サイクル）ので、別々の計算を重ねると待ちが埋まる。必ず通る計算だけなので、余分にはならない。
// 開いたループの、4 つの球との当たりの判定など。寄せるのは、両方のブロックに小数の計算が続くときだけ
#define HJ_MAX 88         // 寄せた後のブロックの大きさ（1 回に並べ替えられる数まで）
void ir_hoist_joins(void) {
  for (int i = ir_nrpo - 1; i > 0; i--) {
    IrBlock *J = ir_rpo[i], *D = J->idom, *r[HJ_REGION];
    if (J->npreds < 2 || !D || D == J || !D->last || D->last->op != IR_CBR || !ir_fp_block(J) || !ir_fp_block(D))
      continue;
    int n = hj_region(D, J, r);
    for (int k = 0; k < n; k++)
      for (IrInst *in = r[k]->first; in && n > 0; in = in->next)
        if (hj_barrier(in))
          n = -1;
    if (n < 0)
      continue;
    int size = 0;
    bool moved = false;
    for (IrInst *in = D->first; in; in = in->next)
      size++;
    for (IrInst *in = J->first, *next; in && size < HJ_MAX; in = next) {
      next = in->next;
      if (in->op == IR_PHI)
        continue;
      if (hj_barrier(in))
        break;
      if (in == J->last || ps_fixed(in) || in->op == IR_STORE || (in->op == IR_LOAD && !hj_load_ok(in, r, n, J)))
        continue;
      bool ok = true;
      for (int k = 0; k < ps_noperands(in) && ok; k++) {
        IrInst *v = ps_operand(in, k);
        ok = !v || (v->bb != J && ir_dominates(v->bb, D));
      }
      if (!ok)
        continue;
      ir_remove(in);
      ir_insert_before(D->last, in);
      size++;
      moved = true;
    }
    // 分岐を決める比較は、分岐のすぐ前に（離れると、フラグをほかの命令が壊さないよう cset と cbz に分かれる）
    IrInst *c = D->last->a;
    if (!moved || c->bb != D || (c->op != IR_FCMP && c->op != IR_CMP))
      continue;
    bool used = false;
    for (IrInst *in = c->next; in != D->last && !used; in = in->next)
      for (int k = 0; k < ps_noperands(in) && !used; k++)
        used = ps_operand(in, k) == c;
    if (!used) {
      ir_remove(c);
      ir_insert_before(D->last, c);
    }
  }
}
