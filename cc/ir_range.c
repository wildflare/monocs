// 中間表現: 値の範囲（整数が何ビットに収まるか・小数が負にならないか）と、それを使う平方根の確認の省略

#include "ir_int.h"

TLS static int ir_visit_stamp;

// 値 v が、下位 bits ビットを符号拡張（sign）またはゼロ拡張（!sign）した形か
static bool ir_known_fits(int b, bool s, int bits, bool sign) {
  if (sign)
    return (s && b <= bits) || (!s && b < bits);
  return !s && b <= bits;
}

// 結果を覚えないので、1 回の問い合わせで調べる数に上限を設ける（false は常に安全な答え）
TLS static int ir_fits_steps;

// ループの変数に定数を足した v = P + c（c > 0）の上限（2026-12-29。for (uint8_t i = 0; i < 8; i++) の i + 1 など。0〜255 に
// 切り詰めなくてよい）: P が 0 以上の定数から始まり、回ってくるのは v（か、それを切り詰めたもの）が C より小さいときだけなら、
// P は C - 1 まで。わからなければ -1
static int64_t ir_counter_max(IrInst *v) {
  enum { LIM = 1 << 20 };
  IrInst *p = v->a, *k = v->b;
  if (v->op != IR_ADD || v->fp || v->bshift || !k || k->op != IR_CONST || k->imm <= 0 || k->imm > LIM ||
      p->op != IR_PHI || p->fp || p->nargs != 2 || p->bb->npreds != 2)
    return -1;
  for (int i = 0; i < 2; i++) {
    IrInst *x = ir_resolve(p->args[i]), *s = ir_resolve(p->args[1 - i]);
    IrInst *br = p->bb->preds[i]->last;
    if (s->op != IR_CONST || s->imm < 0 || s->imm > LIM || (x != v && !(x->op == IR_EXT && !x->sign && ir_resolve(x->a) == v)) ||
        !br || br->op != IR_CBR || br->bb->succ[0] != p->bb || br->bb->succ[1] == p->bb)
      continue;
    IrInst *c = ir_resolve(br->a);
    if (c->op != IR_CMP || c->fp || c->c || ir_resolve(c->a) != x)
      continue;
    IrInst *lim = ir_resolve(c->b);
    if (lim->op != IR_CONST || lim->imm < 1 || lim->imm > LIM)
      continue;
    int64_t top = c->cond == CC_LT || c->cond == CC_LO ? lim->imm - 1 : c->cond == CC_LE || c->cond == CC_LS ? lim->imm : -1;
    if (top >= 0)
      return (top > s->imm ? top : s->imm) + k->imm;
  }
  return -1;
}

static bool ir_fits_r(IrInst *v, int bits, bool sign, int depth) {
  if (bits >= 64)
    return true;
  if (depth > 16 || ++ir_fits_steps > 256)
    return false;
  if (v->op == IR_ADD && bits < 32) {
    int64_t top = ir_counter_max(v);
    if (top >= 0)
      return top < 1LL << (sign ? bits - 1 : bits);
  }
  if (v->nsw)
    return ir_known_fits(32, true, bits, sign);
  if (v->wform)
    return ir_known_fits(32, false, bits, sign);
  // b をずらす・反転する形にまとめた後（ir_fold_shifted）は、b の幅では決められない。AND なら a より大きくならない
  if ((v->op == IR_AND || v->op == IR_OR || v->op == IR_XOR) && (v->bshift || v->bnot))
    return v->op == IR_AND && ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1);
  switch (v->op) {
  case IR_CONST:
    if (sign)
      return v->imm >= -(1LL << (bits - 1)) && v->imm < (1LL << (bits - 1));
    return (uint64_t)v->imm < (1ULL << bits);
  case IR_EXT:
    return ir_known_fits(v->size * 8, v->sign, bits, sign);
  case IR_LOAD:
  case IR_CALL:
  case IR_XCHG:
    return v->size > 0 && v->size < 8 && ir_known_fits(v->size * 8, v->sign, bits, sign);
  case IR_F2I:       // 負の数・範囲を越えた数でも、w レジスタの命令の結果
  case IR_F2B:
  case IR_RBIT:
  case IR_BSWAP:     // size の幅でゼロ拡張された値
    return v->size < 8 && ir_known_fits(v->size * 8, false, bits, sign);
  case IR_CLZ:       // 0〜64
    return ir_known_fits(7, false, bits, sign);
  case IR_CAS:
  case IR_CMP:
  case IR_FCMP:
  case IR_BOOL:
    return ir_known_fits(1, false, bits, sign);
  case IR_AND: {
    // どちらかがゼロ拡張された狭い値なら、結果も同じ幅に収まる（符号つきなら 1 ビット狭く）
    int b = sign ? bits - 1 : bits;
    if (ir_fits_r(v->a, b, false, depth + 1) || ir_fits_r(v->b, b, false, depth + 1))
      return true;
    return ir_fits_r(v->a, bits, sign, depth + 1) && ir_fits_r(v->b, bits, sign, depth + 1);
  }
  case IR_OR:
  case IR_XOR:
    // 両方が同じように拡張された値なら、ビットごとの演算の結果も同じ
    return ir_fits_r(v->a, bits, sign, depth + 1) && ir_fits_r(v->b, bits, sign, depth + 1);
  case IR_SHL:       // 定数だけずらしても幅に収まる（p[0] << 16 など。2026-12-22）
    return v->b->op == IR_CONST && v->b->imm >= 0 && v->b->imm < bits - 1 &&
           ir_fits_r(v->a, bits - (int)v->b->imm, sign, depth + 1);
  case IR_SHR: {
    // 論理右シフト: 定数だけずらせば、上からその数だけは 0
    int n = v->b->op == IR_CONST && v->b->imm > 0 && v->b->imm < 64 ? (int)v->b->imm : 0;
    int b = sign ? bits - 1 : bits;
    if (b < 1)
      return false;
    return b >= 64 - n || ir_fits_r(v->a, b + n, false, depth + 1);
  }
  case IR_UDIV:      // 商は割られる数より、余りは割られる数・割る数より大きくならない
    return ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1);
  case IR_UREM:
    return ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1) ||
           ir_fits_r(v->b, sign ? bits - 1 : bits, false, depth + 1);
  case IR_SAR:
    // 符号拡張された値の算術右シフト
    return sign && ir_fits_r(v->a, bits, true, depth + 1);
  case IR_SELECT:
    if (v->bshift)      // 片方に計算が入っている（wform は上で見た）
      return false;
    return !v->fp && ir_fits_r(ir_resolve(v->b), bits, sign, depth + 1) &&
           ir_fits_r(ir_resolve(v->c), bits, sign, depth + 1);
  case IR_PHI: {
    // 調べている途中の phi に戻ってきたら、満たすと仮定する（輪の外の定義が満たせば、帰納法で輪の中も満たす）。
    // 調べ終わったら印を消す（別の幅・符号で、または仮定なしで調べ直すことがあるので、結果を残さない）
    // 仮定は同じ符号で、同じかもっと広い幅の問い合わせにだけ使う
    int key = bits * 2 + sign;
    if (v->visit == ir_visit_stamp)
      return (v->fits_key & 1) == sign && bits >= v->fits_key >> 1;
    v->visit = ir_visit_stamp;
    v->fits_key = key;
    bool ok = true;
    for (int i = 0; i < v->nargs && ok; i++)
      ok = ir_fits_r(ir_resolve(v->args[i]), bits, sign, depth + 1);
    v->visit = 0;
    return ok;
  }
  default:
    return false;
  }
}

bool ir_fits(IrInst *v, int bits, bool sign) {
  ir_visit_stamp++;
  ir_fits_steps = 0;
  return ir_fits_r(v, bits, sign, 0);
}

// 浮動小数点の値が負にならないか（-0.0 は負とみなさない。NaN は sqrt で errno を設定しないので構わない）
static bool ir_fp_nonneg(IrInst *v, int depth) {
  v = ir_resolve(v);
  if (depth > 8)
    return false;
  switch (v->op) {
  case IR_FMUL:
    return ir_resolve(v->a) == ir_resolve(v->b) ||    // x * x
           (ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1));
  case IR_FADD:
    return ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1);
  case IR_FMADD:                                      // c + a*b
    return (ir_resolve(v->a) == ir_resolve(v->b) ||
            (ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1))) &&
           ir_fp_nonneg(v->c, depth + 1);
  case IR_FABS:
  case IR_FSQRT:
    return true;
  case IR_FCONST:
    return v->fsz == 8 ? !((uint64_t)v->imm >> 63) : !(((uint64_t)v->imm >> 31) & 1);
  default:
    return false;
  }
}

// ここに来るまでの分岐で、v が負でない（か NaN）とわかっているか（if (q > 0) … sqrt(q) など。2026-12-22）。NaN なら
// sqrt は errno を変えないので、「v < c が偽」でもよい
static bool ir_fp_guarded(IrInst *v, IrBlock *bb) {
  for (int i = 0; bb && i < 32; i++, bb = bb->idom == bb ? NULL : bb->idom) {
    if (bb->npreds != 1)
      continue;
    IrBlock *p = bb->preds[0];
    IrInst *br = p->last, *c = br && br->op == IR_CBR ? br->a : NULL;
    if (!c || c->op != IR_FCMP || p->succ[0] == p->succ[1])
      continue;
    bool on = p->succ[0] == bb, left = ir_resolve(c->a) == v;
    IrInst *k = ir_resolve(left ? c->b : c->a);
    if ((!left && ir_resolve(c->b) != v) || k->op != IR_FCONST)
      continue;
    // k は 0 か正の数
    if (k->fsz == 8 ? k->imm < 0 || (uint64_t)k->imm > 0x7ff0000000000000ULL
                    : ((uint32_t)k->imm >> 31) || (uint32_t)k->imm > 0x7f800000u)
      continue;
    bool gt = c->cond == CC_FGT || c->cond == CC_FGE, lt = c->cond == CC_FLT || c->cond == CC_FLE;
    if ((left ? gt : lt) ? on : (left ? lt : gt) && !on)
      return true;
  }
  return false;
}

void ir_mark_sqrt(void) {
  if (!ir_has_fsqrt)
    return;   // この関数に平方根の命令はない（作るのは ir_math_builtin だけ。2026-11-27）
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (bb->reachable)
      for (IrInst *in = bb->first; in; in = in->next)
        if (in->op == IR_FSQRT && !in->sqrt_nonneg && (ir_fp_nonneg(in->a, 0) || ir_fp_guarded(ir_resolve(in->a), bb)))
          in->sqrt_nonneg = true;
  }
}
