// 中間表現: 型の変換と演算

#include "ir_int.h"

IrInst *ir_cast(IrInst *v, Type *from, Type *to) {
  if (to->kind == TY_VOID)
    return v;
  if (ir_struct_ty(to) && ir_struct_ty(from))
    return v; // 構造体の値（アドレス）のまま
  if (!ir_value_ty(to) || (!ir_value_ty(from) && !ir_aggregate_ty(from)))
    ir_unsupported();
  if (ir_fp_ty(to)) {
    if (ir_fp_ty(from)) {
      if (from->size == to->size)
        return v;
      IrInst *in = ir_un(IR_F2F, v);
      ir_set_class(in, to);
      return in;
    }
    IrInst *in = ir_un(IR_I2F, v);
    in->sign = ir_is_signed(from);
    ir_set_class(in, to);
    return in;
  }
  if (ir_fp_ty(from)) {
    if (to->kind == TY_BOOL)
      return ir_fcmp(v, ir_fzero(from->size), CC_NE);
    IrInst *in = ir_un(IR_F2I, v);
    in->sign = ir_is_signed(to);
    in->size = to->size == 8 ? 8 : 4;     // int までは w レジスタに（範囲を越えたとき、GCC と同じく端の値になる。2026-12-28）
    return ir_normalize(in, to);
  }
  return ir_normalize(v, to);
}

// 2 のべき乗（bits は float・double のビット列）の逆数のビット列。正確に表せなければ 0
// x / 32 は x * 0.03125 と、どんな x でも（非正規化数・無限大・NaN でも）1 ビットも違わない。割り算は 19 サイクル、
// 掛け算は 4 サイクル（2026-12-23。GCC も -ffast-math なしでする）
uint64_t ir_fp_recip(uint64_t bits, int size) {
  int m = size == 8 ? 52 : 23, bias = size == 8 ? 1023 : 127;
  uint64_t frac = bits & ((1ULL << m) - 1), sign = bits >> (size * 8 - 1) & 1;
  int e = (int)(bits >> m & (uint64_t)(2 * bias + 1));
  int r = 2 * bias - e;
  if (frac || e == 0 || r <= 0 || r > 2 * bias)
    return 0;
  return sign << (size * 8 - 1) | (uint64_t)r << m;
}

// 二項演算（オペランドは通常の算術変換を済ませてある）
IrInst *ir_binary(NodeKind kind, IrInst *l, IrInst *r, Type *opty, Type *resty) {
  if (ir_fp_ty(opty)) {
    IrOp fop;
    switch (kind) {
    case ND_ADD: fop = IR_FADD; break;
    case ND_SUB: fop = IR_FSUB; break;
    case ND_MUL: fop = IR_FMUL; break;
    case ND_DIV: fop = IR_FDIV; break;
    case ND_EQ: return ir_fcmp(l, r, CC_EQ);
    case ND_NE: return ir_fcmp(l, r, CC_NE);
    case ND_LT: return ir_fcmp(l, r, CC_FLT);
    case ND_LE: return ir_fcmp(l, r, CC_FLE);
    case ND_GT: return ir_fcmp(l, r, CC_FGT);
    case ND_GE: return ir_fcmp(l, r, CC_FGE);
    default: ir_unsupported();
    }
    uint64_t inv = fop == IR_FDIV && r->op == IR_FCONST ? ir_fp_recip((uint64_t)r->imm, r->fsz) : 0;
    if (inv) {
      fop = IR_FMUL;
      r = ir_fconst(inv, r->fsz);
    }
    IrInst *in = ir_bin(fop, l, r);
    ir_set_class(in, opty);
    return in;
  }
  bool sign = ir_is_signed(opty);
  IrOp op;
  switch (kind) {
  case ND_ADD: op = IR_ADD; break;
  case ND_SUB: op = IR_SUB; break;
  case ND_MUL: op = IR_MUL; break;
  case ND_DIV: op = sign ? IR_SDIV : IR_UDIV; break;
  case ND_REM: op = sign ? IR_SREM : IR_UREM; break;
  case ND_BITAND: op = IR_AND; break;
  case ND_BITOR: op = IR_OR; break;
  case ND_BITXOR: op = IR_XOR; break;
  case ND_SHL: op = IR_SHL; break;
  case ND_SHR: op = IR_SHR; break;
  case ND_SAR: op = IR_SAR; break;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: {
    IrInst *in = ir_bin(IR_CMP, l, r);
    switch (kind) {
    case ND_EQ: in->cond = CC_EQ; break;
    case ND_NE: in->cond = CC_NE; break;
    case ND_LT: in->cond = sign ? CC_LT : CC_LO; break;
    case ND_LE: in->cond = sign ? CC_LE : CC_LS; break;
    case ND_GT: in->cond = sign ? CC_GT : CC_HI; break;
    default:    in->cond = sign ? CC_GE : CC_HS; break;
    }
    return in;
  }
  default:
    ir_unsupported();
  }
  ir_has_div |= kind == ND_DIV || kind == ND_REM;
  // 32 ビット以下の右シフトは、拡張した値で正しい（符号なしはゼロ拡張、符号つきは符号拡張してある）
  IrInst *in = ir_bin(op, l, r);
  if (opty->size == 4 && resty->size == 4) {
    // 符号つきの int: あふれは未定義動作なので、正しいプログラムでは結果は 32 ビットに収まる（GCC と同じ前提）
    if (sign && (op == IR_ADD || op == IR_SUB || op == IR_MUL || op == IR_SDIV || op == IR_SREM))
      in->nsw = true;
    // 符号なしの 32 ビット: w レジスタの命令にすれば、結果は自動でゼロ拡張される
    if (!sign && (op == IR_ADD || op == IR_SUB || op == IR_MUL || op == IR_SHL))
      in->wform = true;
  }
  return ir_normalize(in, resty);
}

bool ir_is_binary(NodeKind k) {
  switch (k) {
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
    return true;
  default:
    return false;
  }
}

// 複合代入・後置の増減の右辺: gen_int.h の gen_expr_null_lhs と同じ式を作り、ND_NULL_EXPR を cur にする
IrInst *ir_update(NodeKind kind, Type *ty, Node *rhs, IrInst *cur) {
  Node null = {.kind = ND_NULL_EXPR, .ty = ty, .tok = rhs->tok};
  Node expr = {.kind = kind, .m.lhs = &null, .m.rhs = rhs, .tok = rhs->tok};
  add_type(&expr);
  IrInst *saved = ir_null_val;
  ir_null_val = cur;
  IrInst *v = ir_expr(new_cast(&expr, ty));
  ir_null_val = saved;
  return v;
}

// 積和演算にまとめる（1 つの式の中の a*b + c など。C の FP_CONTRACT。GCC と同じく、既定では GNU の規格の
// ときだけ。-ffp-contract=on・off で変えられる）。掛け算の途中で丸めないので、最後の桁が変わることがある
static bool ir_fp_mul_of(Node *n, Type *ty) {
  return n->kind == ND_MUL && n->ty->kind == ty->kind && n->m.lhs->ty->kind == ty->kind &&
         n->m.rhs->ty->kind == ty->kind;
}

// node が a*b + c などの形なら、まとめる命令と n = {a, b, c}（ir_vec_plan.c も、同じ形を同じようにまとめるために使う）
bool ir_fp_contract_match(Node *node, IrOp *op, Node *n[3]) {
  Type *ty = node->ty;
  bool on = opt_fp_contract >= 0 ? opt_fp_contract : !is_iso_std;
  if (!IR_HAS_FMA || !on || (node->kind != ND_ADD && node->kind != ND_SUB) ||
      (ty->kind != TY_DOUBLE && ty->kind != TY_FLOAT) || node->m.lhs->ty->kind != ty->kind ||
      node->m.rhs->ty->kind != ty->kind)
    return false;
  Node *l = node->m.lhs, *r = node->m.rhs, *mul, *c;
  if (ir_fp_mul_of(r, ty)) {    // c + a*b、c - a*b
    mul = r;
    c = l;
    *op = node->kind == ND_ADD ? IR_FMADD : IR_FMSUB;
  } else if (ir_fp_mul_of(l, ty)) {     // a*b + c、a*b - c
    mul = l;
    c = r;
    *op = node->kind == ND_ADD ? IR_FMADD : IR_FNMSUB;
  } else {
    return false;
  }
  n[0] = mul->m.lhs;
  n[1] = mul->m.rhs;
  n[2] = c;
  return true;
}

IrInst *ir_fp_contract(Node *node) {
  IrOp op;
  Node *n[3];
  if (!ir_fp_contract_match(node, &op, n))
    return NULL;
  bool c_first = n[2] == node->m.lhs;     // 左から順に評価する
  IrInst *c = c_first ? ir_expr(n[2]) : NULL;
  IrInst *a = ir_expr(n[0]);
  IrInst *b = ir_expr(n[1]);
  if (!c_first)
    c = ir_expr(n[2]);
  if (ir_contract_early) {
    IrInst *in = ir_new(op);
    in->a = a;
    in->b = b;
    in->c = c;
    ir_set_class(in, node->ty);
    return ir_emit(in);
  }
  // 掛け算と足し算で作り、まとめてよいことを imm に印しておく（1 は a、2 は b が掛け算。ir_fuse_fma）
  IrInst *m = ir_new(IR_FMUL);
  m->a = a;
  m->b = b;
  ir_set_class(m, node->ty);
  m = ir_emit(m);
  IrInst *in = ir_new(node->kind == ND_ADD ? IR_FADD : IR_FSUB);
  in->a = c_first ? c : m;
  in->b = c_first ? m : c;
  in->imm = c_first ? 2 : 1;
  ir_set_class(in, node->ty);
  return ir_emit(in);
}

// 印のある足し算を積和にする。積をほかでも使うなら、しない: 掛け算はどのみち要り、A53 の積和（8 サイクル）は
// 足し算（4 サイクル）より遅い（GCC と同じ考え。2026-12-23）
void ir_fuse_fma(void) {
  bool counted = false;
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next) {
      if ((in->op != IR_FADD && in->op != IR_FSUB) || !in->imm)
        continue;
      int side = (int)in->imm;
      in->imm = 0;
      if (!counted)
        ir_count_uses();
      counted = true;
      IrInst *m = side == 1 ? in->a : in->b, *c = side == 1 ? in->b : in->a;
      if (m->op != IR_FMUL || m->uses != 1 || m->bb != in->bb)
        continue;
      in->op = in->op == IR_FADD ? IR_FMADD : side == 1 ? IR_FNMSUB : IR_FMSUB;
      in->a = m->a;
      in->b = m->b;
      in->c = c;
      m->uses = 0;
      ir_remove(m);
    }
}
