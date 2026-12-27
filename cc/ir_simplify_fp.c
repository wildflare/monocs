// 中間表現: 浮動小数点の簡約（2026-12-28。Quake を GCC と関数ごとに比べて見つけた）

#include "ir_int.h"

//
// - 定数どうしの計算（1.0 / 0x100000 など）は、コンパイルのときにする。答えが有限で、0 で割らないときだけ（印の立つ計算は残す）。
//   丸めは「最も近い数へ」とみなす（GCC の既定 -fno-rounding-math と同じ）
// - double を通すだけの float の計算（float z = 1.0 / x など）は、float で計算する。+ - * / では、double で計算してから丸めても、
//   初めから float で丸めても、答えは 1 ビットも違わない（53 ≧ 2 × 24 + 2。どの丸めの向きでも）。割り算は 22 → 13 サイクル
// - x * 65536 を整数にするのは fcvtzs w, s, #16、整数を 2 のべき乗で割って小数にするのは scvtf s, w, #16 の 1 命令
// - (int)ceil(x) は fcvtps
//
static double ir_fc_val(const IrInst *v) {
  if (v->fsz == 8) {
    double d;
    memcpy(&d, &v->imm, 8);
    return d;
  }
  uint32_t u = (uint32_t)v->imm;
  float f;
  memcpy(&f, &u, 4);
  return f;
}

static IrInst *ir_fc_new(IrInst *pos, double d, int fsz) {
  IrInst *k = ir_new(IR_FCONST);
  k->fp = true;
  k->fsz = (uint8_t)fsz;
  if (fsz == 8) {
    memcpy(&k->imm, &d, 8);
  } else {
    float f = (float)d;
    uint32_t u;
    memcpy(&u, &f, 4);
    k->imm = u;
  }
  ir_insert_before(pos, k);
  return k;
}

// 0 でない、ふつうの大きさ（非正規化数・無限大・NaN でない。float なら float として）の数か
static bool ir_fc_normal(double d, int fsz) {
  double m = d < 0 ? -d : d;
  return fsz == 8 ? m >= 0x1p-1022 && m <= 0x1.fffffffffffffp1023 : m >= 0x1p-126 && m <= 0x1.fffffep127;
}

static bool ir_fc_ok(IrInst *v) {
  return v->op == IR_FCONST && v->fsz != VEC_FSZ && ir_fc_normal(ir_fc_val(v), v->fsz);
}

static IrInst *ir_fold_fconst(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  if (in->fsz == VEC_FSZ || !ir_fc_ok(a) || !ir_fc_ok(b))
    return NULL;
  double x = ir_fc_val(a), y = ir_fc_val(b), r;
  switch (in->op) {
  case IR_FADD: r = x + y; break;
  case IR_FSUB: r = x - y; break;
  case IR_FMUL: r = x * y; break;
  default:      r = x / y; break;
  }
  return ir_fc_normal(r, in->fsz) ? ir_fc_new(in, r, in->fsz) : NULL;
}

// double の値 v が、float の値を広げただけのものなら、その float（定数なら作る。make が偽なら調べるだけ）
static IrInst *ir_as_float(IrInst *v, IrInst *pos, bool make) {
  if (v->op == IR_F2F && v->fsz == 8 && v->a->fsz == 4)
    return v->a;
  if (v->op != IR_FCONST || v->fsz != 8)
    return NULL;
  double d = ir_fc_val(v);
  if (v->imm && (!ir_fc_normal(d, 4) || (double)(float)d != d))
    return NULL;
  return make ? ir_fc_new(pos, d, 4) : v;
}

static IrInst *ir_new_fp(IrOp op, IrInst *a, IrInst *b, int fsz, IrInst *pos) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = b;
  in->fp = true;
  in->fsz = (uint8_t)fsz;
  ir_insert_before(pos, in);
  return in;
}

// (float)(double の計算)
static IrInst *ir_narrow_f2f(IrInst *in) {
  IrInst *x = in->a;
  if (in->fsz != 4 || x->fsz != 8)
    return NULL;
  if (x->op == IR_FCONST && ir_fc_normal(ir_fc_val(x), 4))
    return ir_fc_new(in, ir_fc_val(x), 4);
  if (x->op == IR_F2F && x->a->fsz == 4)
    return x->a;
  switch (x->op) {
  case IR_FDIV:
    if (x->next != in)      // 割り算は遅いので、double のほうも要るかもしれないときは増やさない
      return NULL;
    break;
  case IR_FADD: case IR_FSUB: case IR_FMUL:
    break;
  default:
    return NULL;
  }
  if (!ir_as_float(x->a, in, false) || !ir_as_float(x->b, in, false))
    return NULL;
  IrInst *a = ir_as_float(x->a, in, true), *b = ir_as_float(x->b, in, true);
  uint64_t inv = x->op == IR_FDIV && b->op == IR_FCONST ? ir_fp_recip((uint64_t)b->imm, 4) : 0;
  if (inv) {
    b = ir_new_fp(IR_FCONST, NULL, NULL, 4, in);
    b->imm = (int64_t)inv;
  }
  return ir_new_fp(inv ? IR_FMUL : x->op, a, b, 4, in);
}

// float を広げて比べるなら、float のまま。float で表せない定数は、x < 0.01 なら 0.01 のすぐ上の float（どの x でも答えは同じ）
static void ir_narrow_fcmp(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  if (a->fsz != 8 || (a->op != IR_F2F && b->op != IR_F2F))
    return;
  if (ir_as_float(a, in, false) && ir_as_float(b, in, false)) {
    in->a = ir_as_float(a, in, true);
    in->b = ir_as_float(b, in, true);
    return;
  }
  bool left = a->op == IR_F2F;
  IrInst *x = left ? a : b, *k = left ? b : a;
  if (x->a->fsz != 4 || !ir_fc_ok(k))
    return;
  double d = ir_fc_val(k);
  if (!ir_fc_normal(d, 4) || (in->cond != CC_FLT && in->cond != CC_FLE && in->cond != CC_FGT && in->cond != CC_FGE))
    return;
  // x が小さい側の比べ（x < k・x <= k・k > x・k >= x）で、等しいときも真なら下の float、ほかは上の float
  bool less = (in->cond == CC_FLT || in->cond == CC_FLE) == left, eq = in->cond == CC_FLE || in->cond == CC_FGE;
  bool up = less != eq;
  float f = (float)d;
  uint32_t u;
  memcpy(&u, &f, 4);
  if (up ? (double)f < d : (double)f > d)
    u += (d > 0) == up ? 1 : (uint32_t)-1;     // 1 つとなりの float（0 から離れる向きなら + 1）
  memcpy(&f, &u, 4);
  if (!ir_fc_normal(f, 4))
    return;
  IrInst *kf = ir_fc_new(in, f, 4);
  in->a = left ? x->a : kf;
  in->b = left ? kf : x->a;
}

// v が 2^n（n は 1〜32）の定数なら n、2^-n なら -n、ほかは 0
static int ir_fc_log2(IrInst *v) {
  if (v->op != IR_FCONST || v->fsz == VEC_FSZ)
    return 0;
  double d = ir_fc_val(v), p = 1;
  for (int n = 1; n <= 32; n++) {
    p *= 2;
    if (d == p)
      return n;
    if (d * p == 1)
      return -n;
  }
  return 0;
}

// 整数にする: 広げただけなら元から、2 のべき乗倍なら固定小数点に、切り上げ・切り下げなどは 1 命令に
static void ir_simplify_f2i(IrInst *in) {
  for (;;) {
    IrInst *x = in->a;
    if (x->op == IR_F2F && x->fsz == 8 && x->a->fsz == 4) {
      in->a = x->a;
    } else if (x->op == IR_FRND && !in->imm && !in->cond && (x->imm <= FR_ROUND)) {
      in->cond = (int)x->imm;
      in->a = x->a;
    } else if (x->op == IR_FMUL && !in->cond) {
      int n = ir_fc_log2(x->b), m = n > 0 ? 0 : ir_fc_log2(x->a);
      if ((n <= 0 && m <= 0) || in->imm + MAX(n, m) > 32)
        return;
      in->imm += MAX(n, m);
      in->a = n > 0 ? x->a : x->b;
    } else {
      return;
    }
  }
}

// 整数 × 2^-n（割り算は、作るときに掛け算になっている）
static IrInst *ir_simplify_fmul_i2f(IrInst *in) {
  for (int k = 0; k < 2; k++) {
    IrInst *x = k ? in->b : in->a;
    int n = -ir_fc_log2(k ? in->a : in->b);
    if (x->op != IR_I2F || n <= 0 || x->imm + n > 32)
      continue;
    IrInst *r = ir_new_fp(IR_I2F, x->a, NULL, in->fsz, in);
    r->sign = x->sign;
    r->imm = x->imm + n;
    return r;
  }
  return NULL;
}

// 広げただけの値の ceil・floor などは、float のまま
static IrInst *ir_simplify_frnd(IrInst *in) {
  IrInst *x = in->a;
  if (in->fsz != 8 || x->op != IR_F2F || x->a->fsz != 4)
    return NULL;
  IrInst *r = ir_new_fp(IR_FRND, x->a, NULL, 4, in);
  r->imm = in->imm;
  return ir_new_fp(IR_F2F, r, NULL, 8, in);
}

// 浮動小数点の命令 in を簡単にする。同じ値になる命令を返すか、書き換えて NULL を返す
IrInst *ir_simplify_fp(IrInst *in) {
  switch (in->op) {
  case IR_FADD: case IR_FSUB: case IR_FDIV:
    return ir_fold_fconst(in);
  case IR_FMUL: {
    IrInst *r = ir_fold_fconst(in);
    return r || in->fsz == VEC_FSZ ? r : ir_simplify_fmul_i2f(in);
  }
  case IR_F2F:
    return ir_narrow_f2f(in);
  case IR_FCMP:
    ir_narrow_fcmp(in);
    return NULL;
  case IR_F2I:
    ir_simplify_f2i(in);
    return NULL;
  case IR_FRND:
    return ir_simplify_frnd(in);
  default:
    return NULL;
  }
}
