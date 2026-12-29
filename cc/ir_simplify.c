// 中間表現: 定数の畳み込みと簡約

#include "ir_int.h"

//
// 最適化（SSA の上で）: 定数の畳み込みと簡約、不要な拡張の除去、共通部分式の除去、不要なコードの除去
//

static bool ir_is_const_val(IrInst *v, int64_t c) {
  return v && v->op == IR_CONST && v->imm == c;
}

static int64_t ir_ext_val(int64_t v, int size, bool sign) {
  switch (size) {
  case 1: return sign ? (int64_t)(int8_t)v : (int64_t)(uint8_t)v;
  case 2: return sign ? (int64_t)(int16_t)v : (int64_t)(uint16_t)v;
  case 4: return sign ? (int64_t)(int32_t)v : (int64_t)(uint32_t)v;
  }
  return v;
}

static bool ir_commutative(IrOp op) {
  return op == IR_ADD || op == IR_MUL || op == IR_AND || op == IR_OR || op == IR_XOR;
}

int ir_log2(int64_t v) {
  if (v <= 0 || (v & (v - 1)))
    return -1;
  int k = 0;
  while ((1LL << k) != v)
    k++;
  return k;
}

static bool ir_fold(IrOp op, int64_t a, int64_t b, int cond, int64_t *r) {
  uint64_t ua = a, ub = b;
  switch (op) {
  case IR_ADD: *r = (int64_t)(ua + ub); return true;
  case IR_SUB: *r = (int64_t)(ua - ub); return true;
  case IR_MUL: *r = (int64_t)(ua * ub); return true;
  case IR_SDIV: if (!b || (a == INT64_MIN && b == -1)) return false; *r = a / b; return true;
  case IR_UDIV: if (!b) return false; *r = (int64_t)(ua / ub); return true;
  case IR_SREM: if (!b || (a == INT64_MIN && b == -1)) return false; *r = a % b; return true;
  case IR_UREM: if (!b) return false; *r = (int64_t)(ua % ub); return true;
  case IR_AND: *r = a & b; return true;
  case IR_OR: *r = a | b; return true;
  case IR_XOR: *r = a ^ b; return true;
  case IR_SHL: if (ub > 63) return false; *r = (int64_t)(ua << ub); return true;
  case IR_SHR: if (ub > 63) return false; *r = (int64_t)(ua >> ub); return true;
  case IR_SAR: if (ub > 63) return false; *r = a >> ub; return true;
  case IR_CMP:
    switch (cond) {
    case CC_EQ: *r = a == b; return true;
    case CC_NE: *r = a != b; return true;
    case CC_LT: *r = a < b; return true;
    case CC_LE: *r = a <= b; return true;
    case CC_GT: *r = a > b; return true;
    case CC_GE: *r = a >= b; return true;
    case CC_LO: *r = ua < ub; return true;
    case CC_LS: *r = ua <= ub; return true;
    case CC_HI: *r = ua > ub; return true;
    case CC_HS: *r = ua >= ub; return true;
    }
    return false;
  default:
    return false;
  }
}

static const int ir_swap_cond[] = {CC_EQ, CC_NE, CC_GT, CC_GE, CC_LT, CC_LE, CC_HI, CC_HS, CC_LO, CC_LS};

static IrInst *ir_simplify_i2f(IrInst *in) {
  IrInst *a = in->a;
  // 整数の定数の変換は、正確に表せるとき（double は 2^53、float は 2^24 まで）だけ畳む（丸めがないので、丸めモードに
  // よらない。2026-12-11。前は 2.0 * x の 2 を毎回 scvtf で作っていた）
  if (a->op == IR_CONST) {
    uint64_t lim = in->fsz == 8 ? 1ULL << 53 : 1ULL << 24;
    bool neg = in->sign && a->imm < 0;
    uint64_t mag = neg ? -(uint64_t)a->imm : (uint64_t)a->imm;
    if (mag <= lim) {
      IrInst *k = ir_new(IR_FCONST);
      k->fp = true;
      k->fsz = in->fsz;
      if (in->fsz == 8) {
        double d = neg ? -(double)mag : (double)mag;
        memcpy(&k->imm, &d, 8);
      } else {
        float f = neg ? -(float)mag : (float)mag;
        uint32_t u;
        memcpy(&u, &f, 4);
        k->imm = u;
      }
      ir_insert_before(in, k);
      return k;
    }
  }
  return NULL;
}

// 1.0 を掛ける計算（2026-12-23。展開した関数に渡した定数など）。丸めがないので、丸めモードにも例外の印にもよらない
static IrInst *ir_simplify_fmul(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  if (in->fsz != 4 && in->fsz != 8)
    return NULL;
  int64_t one = in->fsz == 8 ? 0x3ff0000000000000 : 0x3f800000;
  // 相手が積なら、ほかの式の積と積和にまとめる形になりうるので、そのまま
  if (b->op == IR_FCONST && b->imm == one && a->op != IR_FMUL)
    return a;
  if (a->op == IR_FCONST && a->imm == one && b->op != IR_FMUL)
    return b;
  return NULL;
}

// 右が定数の二項演算
static IrInst *ir_simplify_const(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  int64_t c = b->imm;
  // (x ± c1) ± c2 → x + (±c1 ± c2)（後置の増減 x++ は (x += 1) - 1 の形で来る。2026-11-27）。同じ形
  // （w の命令か・符号つきのあふれなしか）のときだけ
  if ((in->op == IR_ADD || in->op == IR_SUB) && (a->op == IR_ADD || a->op == IR_SUB) && a->b &&
      a->b->op == IR_CONST && !a->fp && a->wform == in->wform && a->nsw == in->nsw) {
    uint64_t t = (in->op == IR_ADD ? (uint64_t)c : 0 - (uint64_t)c) +
                 (a->op == IR_ADD ? (uint64_t)a->b->imm : 0 - (uint64_t)a->b->imm);
    if (in->wform)
      t = (uint32_t)t;
    if (t == 0)
      return a->a;
    in->op = IR_ADD;
    in->a = a->a;
    in->b = ir_const_before(in, (int64_t)t);
    return NULL;
  }
  switch (in->op) {
  case IR_ADD:
  case IR_SUB:
  case IR_OR:
  case IR_XOR:
  case IR_SHL:
  case IR_SHR:
  case IR_SAR:
    if (c == 0)
      return a;
    return NULL;
  case IR_MUL:
    if (c == 1)
      return a;
    if (c == 0)
      return b;
    if (ir_log2(c) > 0) {
      in->op = IR_SHL;
      in->b = ir_const_before(in, ir_log2(c));
    }
    return NULL;
  case IR_UDIV:
    if (c == 1)
      return a;
    if (ir_log2(c) > 0) {
      in->op = IR_SHR;
      in->b = ir_const_before(in, ir_log2(c));
    }
    return NULL;
  case IR_SDIV:
    if (c == 1)
      return a;
    return NULL;
  case IR_AND:
    if (c == -1)
      return a;
    if (c == 0)
      return b;
    // 広げた値の下のビットだけ: 広げる前から取る。もう幅に収まっている値の & は要らない（2026-12-29）
    if (c > 0 && a->op == IR_EXT && a->size < 8 && (uint64_t)c < 1ULL << (a->size * 8 - a->sign)) {
      in->a = a = a->a;
    }
    if (c > 0 && !((uint64_t)c & ((uint64_t)c + 1)) && ir_fits(a, 64 - __builtin_clzll((uint64_t)c), false))
      return a;
    return NULL;
  default:
    return NULL;
  }
}

// (x >> n) | (x << (幅 - n)) を ror に（2026-12-22。| は ^・+ でもよい。重なるビットがない）
bool ir_match_ror(IrInst *in) {
  if (in->op != IR_OR && in->op != IR_XOR && in->op != IR_ADD)
    return false;
  IrInst *r = in->a->op == IR_SHR ? in->a : in->b, *l = r == in->a ? in->b : in->a;
  if (r->op != IR_SHR || l->op != IR_SHL || r->bshift || l->bshift || r->a != l->a || r->b->op != IR_CONST || l->b->op != IR_CONST)
    return false;
  int64_t n = r->b->imm, w = l->wform ? 32 : 64;
  if (n <= 0 || n >= w || l->b->imm != w - n || l->nsw || in->nsw || (w == 32 && !ir_fits(r->a, 32, false)))
    return false;
  in->op = IR_ROR;
  in->wform = w == 32;
  in->a = r->a;
  in->b = r->b;
  return true;
}

// x が 0 かどうかだけを見るとき: 符号つきの x % 2^k は x & (2^k - 1) でよい（2026-12-22）
static IrInst *ir_simplify_test(IrInst *in, IrInst *x) {
  if (x->op != IR_SREM || x->b->op != IR_CONST)
    return x;
  uint64_t c = x->b->imm < 0 ? 0 - (uint64_t)x->b->imm : (uint64_t)x->b->imm;
  if (!c || (c & (c - 1)))
    return x;
  IrInst *m = ir_new(IR_AND);
  m->a = x->a;
  m->b = ir_const_before(in, (int64_t)(c - 1));
  ir_insert_before(in, m);
  return m;
}

// 二項演算と比較
// 定数との比べ c を、x の下の境界（*lo）か上の境界に分ける（どちらも含む）。符号つきなら *sign
static bool cmp_bound(IrInst *c, int64_t *k, bool *lo, bool *sign) {
  if (c->op != IR_CMP || c->c || c->a->fp || c->b->op != IR_CONST)
    return false;
  *k = c->b->imm;
  *sign = c->cond == CC_LT || c->cond == CC_LE || c->cond == CC_GT || c->cond == CC_GE;
  *lo = c->cond == CC_GT || c->cond == CC_GE || c->cond == CC_HI || c->cond == CC_HS;
  switch (c->cond) {
  case CC_LE: case CC_GE: case CC_LS: case CC_HS: return true;
  case CC_LT: return (*k)-- != INT64_MIN;
  case CC_GT: return (*k)++ != INT64_MAX;
  case CC_LO: return (*k)-- != 0;
  case CC_HI: return (*k)++ != -1;
  }
  return false;
}

// (x >= A) & (x <= B)、(x < A) | (x > B) を、x - A と B - A の 1 回の比べに（&&・|| は構文から作るときに。ir_expr.c の
// ir_range_check）。値は 64 ビットに広げてあるので、引き算も比べも 64 ビットでよい（2026-12-29）
static bool ir_match_range(IrInst *in) {
  int64_t k1, k2;
  bool lo1, lo2, s1, s2;
  if ((in->op != IR_AND && in->op != IR_OR) || in->a->op != IR_CMP || in->b->op != IR_CMP || in->a->a != in->b->a ||
      !cmp_bound(in->a, &k1, &lo1, &s1) || !cmp_bound(in->b, &k2, &lo2, &s2) || lo1 == lo2 || s1 != s2)
    return false;
  int64_t lo = lo1 ? k1 : k2, hi = lo1 ? k2 : k1;
  if (in->op == IR_OR) {    // x <= hi || x >= lo の外は [hi + 1, lo - 1]
    int64_t a = (int64_t)((uint64_t)hi + 1), b = (int64_t)((uint64_t)lo - 1);
    if (s1 ? hi >= lo : (uint64_t)hi >= (uint64_t)lo)
      return false;
    lo = a;
    hi = b;
  }
  if (s1 ? lo > hi : (uint64_t)lo > (uint64_t)hi)
    return false;
  IrInst *d = ir_new(IR_SUB);
  d->a = in->a->a;
  d->b = ir_const_before(in, lo);
  ir_insert_before(in, d);
  in->cond = in->op == IR_AND ? CC_LS : CC_HI;
  in->op = IR_CMP;
  in->a = d;
  in->b = ir_const_before(in, (int64_t)((uint64_t)hi - (uint64_t)lo));
  return true;
}

static IrInst *ir_simplify_bin(IrInst *in) {
  if (ir_match_ror(in) || ir_match_range(in))
    return NULL;
  // (a & k) ^ (b & k) は (a ^ b) & k（| も。2026-12-29）
  if ((in->op == IR_XOR || in->op == IR_OR) && in->a->op == IR_AND && in->b->op == IR_AND && in->a->b->op == IR_CONST &&
      in->b->b->op == IR_CONST && in->a->b->imm == in->b->b->imm && in->a->b->imm > 0) {
    IrInst *x = ir_new(in->op);
    x->a = in->a->a;
    x->b = in->b->a;
    ir_insert_before(in, x);
    in->op = IR_AND;
    in->b = in->a->b;
    in->a = x;
    in->wform = in->nsw = false;    // k は正なので、上のビットは 0
  }
  IrInst *a = in->a, *b = in->b;
  if (a->op == IR_CONST && b->op != IR_CONST && (ir_commutative(in->op) || in->op == IR_CMP)) {
    in->a = b;
    in->b = a;
    if (in->op == IR_CMP)
      in->cond = ir_swap_cond[in->cond];
    a = in->a;
    b = in->b;
  }
  int64_t r;
  if (a->op == IR_CONST && b->op == IR_CONST && ir_fold(in->op, a->imm, b->imm, in->cond, &r)) {
    if (in->wform)
      r = (int64_t)(uint32_t)r;
    else if (in->nsw)
      r = (int64_t)(int32_t)r;
    return ir_const_before(in, r);
  }
  if (b->op != IR_CONST) {
    if (a == b && (in->op == IR_SUB || in->op == IR_XOR))
      return ir_const_before(in, 0);
    return NULL;
  }
  if (in->op == IR_CMP && b->imm == 0 && (in->cond == CC_EQ || in->cond == CC_NE))
    in->a = ir_simplify_test(in, a);
  if (in->op == IR_CMP && (b->imm == 0 || b->imm == 1) && (in->cond == CC_NE || in->cond == CC_EQ) && !in->a->fp &&
      ir_fits(in->a, 1, false)) {
    if ((in->cond == CC_NE) == (b->imm == 0))
      return in->a;     // 0 か 1 の値の != 0・== 1
    if (b->imm == 1) {  // != 1 は == 0
      in->cond = CC_EQ;
      in->b = ir_const_before(in, 0);
    }
  }
  return ir_simplify_const(in);
}

// すべて同じ値の phi はその値
static IrInst *ir_simplify_phi(IrInst *in) {
  IrInst *same = NULL;
  for (int i = 0; i < in->nargs; i++) {
    IrInst *op = in->args[i];
    if (op == same || op == in)
      continue;
    if (same)
      return NULL;
    same = op;
  }
  return same;
}

// 条件分岐: 0 との比較・真偽値への変換をはずす（cbz・cbnz にできる）
static IrInst *ir_simplify_cbr(IrInst *in) {
  IrInst *a = in->a = ir_simplify_test(in, in->a);
  if (a->op == IR_BOOL) {
    in->a = a->a;
    return NULL;
  }
  if (a->op == IR_CMP && ir_is_const_val(a->b, 0) && (a->cond == CC_NE || a->cond == CC_EQ)) {
    in->a = a->a;
    if (a->cond == CC_EQ) {
      IrBlock *t = in->bb->succ[0];
      in->bb->succ[0] = in->bb->succ[1];
      in->bb->succ[1] = t;
    }
    return NULL;
  }
  return NULL;
}

// 下位 32 ビットしか使わない積で、定数が 32 ビットに入らないなら、w レジスタの掛け算に（ポインタの差を int で使うときの
// 逆数など。定数を作る命令が 4 → 2。2026-12-28）
static IrInst *ir_narrow_mul(IrInst *in, IrInst *m) {
  if (m->op != IR_MUL || m->fp || m->wform || m->nsw || m->b->op != IR_CONST || m->b->imm == (int32_t)m->b->imm)
    return NULL;
  IrInst *w = ir_new(IR_MUL);
  w->a = m->a;
  w->b = ir_const_before(in, (int64_t)(uint32_t)m->b->imm);
  w->wform = true;
  ir_insert_before(in, w);
  return w;
}

// 1 つの命令を簡単にする。同じ値になる命令（置き換え先）を返すか、命令を書き換えて NULL を返す
static IrInst *ir_simplify(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  switch (in->op) {
  case IR_STORE:
    // size バイトの書き込みは下位 size バイトしか書かないので、値が size バイト以上への拡張なら、拡張の前の値を
    // 書く（strb の前の uxtb など。2026-11-27）
    while (b && !b->fp && in->size < 8 && b->op == IR_EXT && b->size >= in->size && !b->a->fp) {
      in->b = b = b->a;
    }
    if (b && !b->fp && in->size <= 4) {
      IrInst *w = ir_narrow_mul(in, b);
      if (w)
        in->b = w;
    }
    return NULL;
  case IR_EXT:
    if (a->op == IR_CONST)
      return ir_const_before(in, ir_ext_val(a->imm, in->size, in->sign));
    if (ir_fits(a, in->size * 8, in->sign))
      return a;
    if (a->op == IR_EXT && a->size >= in->size) {
      in->a = a->a; // 外側の方が狭い: 内側の拡張は要らない
      return NULL;
    }
    if (in->size <= 4) {
      IrInst *w = ir_narrow_mul(in, a);
      if (w)
        in->a = w;
    }
    return NULL;
  case IR_I2F:
    return ir_simplify_i2f(in);
  case IR_F2B:      // 読み替えて戻しただけなら元の値
    return a->op == IR_B2F && in->size == 8 ? a->a : NULL;
  case IR_B2F:
    while (a->op == IR_EXT && a->size >= in->fsz)
      a = in->a = a->a;
    return a->op == IR_F2B && a->size == in->fsz ? a->a : NULL;
  case IR_BOOL:
    a = in->a = ir_simplify_test(in, a);
    if (a->op == IR_CONST)
      return ir_const_before(in, a->imm != 0);
    if (ir_fits(a, 1, false))
      return a;
    return NULL;
  case IR_RBIT:
  case IR_CLZ:
    if (a->op == IR_CONST)
      return ir_const_before(in, in->op == IR_RBIT ? (int64_t)const_rbit(a->imm, in->size * 8) : const_clz(a->imm, in->size * 8));
    return NULL;
  case IR_BSWAP:
    if (a->op == IR_CONST) {
      uint64_t u = a->imm, r = 0;
      for (int i = 0; i < in->size; i++)
        r = (r << 8) | ((u >> (8 * i)) & 0xff);
      return ir_const_before(in, (int64_t)r);
    }
    return NULL;
  case IR_NEG:
  case IR_NOT:
    if (a->op == IR_CONST) {
      int64_t r = in->op == IR_NEG ? (int64_t)(0 - (uint64_t)a->imm) : ~a->imm;
      if (in->wform)
        r = (int64_t)(uint32_t)r;
      else if (in->nsw)
        r = (int64_t)(int32_t)r;
      return ir_const_before(in, r);
    }
    return NULL;
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_SDIV: case IR_UDIV: case IR_SREM: case IR_UREM:
  case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR: case IR_SAR: case IR_CMP:
    return ir_simplify_bin(in);
  case IR_FMUL: {
    IrInst *r = ir_simplify_fp(in);
    return r ? r : ir_simplify_fmul(in);
  }
  case IR_FADD: case IR_FSUB: case IR_FDIV: case IR_F2F: case IR_FCMP: case IR_F2I: case IR_FRND:
    return ir_simplify_fp(in);
  case IR_PHI:
    return ir_simplify_phi(in);
  case IR_CBR:
    return ir_simplify_cbr(in);
  default:
    return NULL;
  }
}

void ir_simplify_all(void) {
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      if (in->repl)
        continue;
      if (ir_repl_pending)
        ir_resolve_operands(in);   // 置き換えがまだなければ、どの入力もたどる先がない（2026-11-27）
      IrInst *r = ir_simplify(in);
      if (r && r != in) {
        in->repl = r;
        ir_repl_pending = true;
      }
    }
  }
  if (ir_repl_pending)
    ir_fixup();
}
