// 中間表現: 計算を分岐の前に寄せる。if の後の小数の計算（前の計算と重ねて並べ替えられるように。ir_presched.c）と、割り算の答えを
// 待つ間にできる、次の回の計算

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

// 割り算の余りで決まる分岐の後の、ループを続ける側の計算を、分岐の前に（2026-12-29。素数の for (d = 3; d * d <= n; d += 2)
// if (n % d == 0) … の d += 2 と d * d）: 余りの引き算（msub）を待つ間に掛け算が進む。通らなければ捨てるだけの、止まらない安い
// 計算を HD_MAX 個まで。GCC も同じ順に並べる
#define HD_MAX 3

// v は、ブロック bb の中の（定数でない数での）割り算から作るか
static bool hd_from_div(IrInst *v, IrBlock *bb, int depth) {
  if (!v || v->bb != bb || depth > 4 || v->op == IR_PHI)
    return false;
  if (v->op == IR_SDIV || v->op == IR_UDIV || v->op == IR_SREM || v->op == IR_UREM)
    return true;
  return !v->fp && (v->op == IR_CMP || v->op == IR_SUB || v->op == IR_MUL || v->op == IR_EXT || v->op == IR_AND) &&
         (hd_from_div(v->a, bb, depth + 1) || hd_from_div(v->b, bb, depth + 1));
}

static bool hd_cheap(IrInst *in) {
  switch (in->op) {
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR: case IR_SAR: case IR_EXT:
    return !in->fp;
  default:
    return false;
  }
}

void ir_hoist_after_div(void) {
  if (!ir_has_div)
    return;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *A = ir_rpo[i];
    if (!A->last || A->last->op != IR_CBR || A->nsucc != 2 || A->succ[0] == A->succ[1] || !hd_from_div(A->last->a, A, 0))
      continue;
    for (int k = 0; k < 2; k++) {
      IrBlock *S = A->succ[k];
      bool back = false;        // S から、A を回るループの頭へ戻るか
      for (int j = 0; j < S->nsucc; j++)
        back |= S->succ[j]->idom && ir_dominates(S->succ[j], A);
      if (S->npreds != 1 || !back)
        continue;
      IrInst *c = A->last->a, *pos = c->op == IR_CMP && c->next == A->last ? c : A->last;   // 比べと分岐は離さない
      int n = 0;
      for (IrInst *in = S->first, *next; in && n < HD_MAX; in = next) {
        next = in->next;
        if (in->op != IR_CONST && !hd_cheap(in))
          continue;
        if ((in->a && in->a->bb == S) || (in->b && in->b->bb == S) || in->c)
          continue;
        ir_remove(in);
        ir_insert_before(pos, in);
        n += in->op != IR_CONST;
      }
    }
  }
}
