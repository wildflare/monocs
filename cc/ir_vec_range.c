// 中間表現: ループのベクトル化の、要素の型と値の範囲

#include "ir_vec_int.h"

// 扱う要素の型
VecClass ir_vec_class(Type *ty) {
  if (!ty || (ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    return VC_NONE;
  if (ty->kind == TY_FLOAT)
    return VC_F32;
  if (ty->kind == TY_DOUBLE)
    return VC_F64;
  if (is_integer(ty) && ty->size <= 4 && ty->kind != TY_BITINT && ty->kind != TY_BOOL)
    return VC_INT;
  return VC_NONE;
}

//
// 値の範囲
//
VecRange ir_vec_type_range(Type *ty) {
  int bits = ty->size * 8;
  if (ir_is_signed(ty))
    return (VecRange){-(1LL << (bits - 1)), (1LL << (bits - 1)) - 1};
  return (VecRange){0, (1LL << bits) - 1};
}

bool ir_vec_within(VecRange a, VecRange b) { return a.lo >= b.lo && a.hi <= b.hi; }

bool ir_vec_fits_u(VecRange r, int w) { return r.lo >= 0 && r.hi < (1LL << (w * 8)); }

bool ir_vec_fits_s(VecRange r, int w) { return r.lo >= -(1LL << (w * 8 - 1)) && r.hi < (1LL << (w * 8 - 1)); }

bool ir_vec_const_node(Node *n, int64_t *v) {
  while (n->kind == ND_CAST && ir_vec_class(n->ty) == VC_INT && ir_vec_class(n->m.lhs->ty) == VC_INT &&
         n->ty->size >= n->m.lhs->ty->size)
    n = n->m.lhs;
  if (n->kind != ND_NUM || !is_integer(n->ty))
    return false;
  *v = eval_sign_extend(n->ty, n->num.val);
  return true;
}

int ir_vec_find_tmp(VecPlan *P, Obj *var) {
  for (int i = 0; i < P->ntmp; i++)
    if (P->tmp[i].var == var)
      return i;
  return -1;
}


// 32 ビット以下の整数の式 e の値の範囲（型の範囲より狭くわかるとき）
VecRange ir_vec_range(VecPlan *P, Node *e, int depth) {
  VecRange ty = ir_vec_type_range(e->ty), a, b, r;
  int64_t k;
  if (depth > 16)
    return ty;
  switch (e->kind) {
  case ND_NUM:
    k = eval_sign_extend(e->ty, e->num.val);
    return (VecRange){k, k};
  case ND_NULL_EXPR:
    return P->cur.r;
  case ND_VAR: {
    int i = ir_vec_find_tmp(P, e->m.var);
    return i >= 0 && P->tmp[i].v.node >= 0 ? P->tmp[i].v.r : ty;
  }
  case ND_CAST:
    if (ir_vec_class(e->m.lhs->ty) != VC_INT)
      return ty;
    r = ir_vec_range(P, e->m.lhs, depth + 1);
    break;
  case ND_POS:
    return ir_vec_range(P, e->m.lhs, depth + 1);
  case ND_NEG:
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    r = (VecRange){-a.hi, -a.lo};
    break;
  case ND_COND: {
    bool max;
    Node *x, *y;
    if (!ir_vec_minmax(e->ctrl.cond, e->ctrl.then, e->ctrl.els, &max, &x, &y)) {
      if (ir_vec_class(e->ctrl.then->ty) != VC_INT || ir_vec_class(e->ctrl.els->ty) != VC_INT)
        return ty;
      a = ir_vec_range(P, e->ctrl.then, depth + 1);
      b = ir_vec_range(P, e->ctrl.els, depth + 1);
      r = (VecRange){MIN(a.lo, b.lo), MAX(a.hi, b.hi)};
      break;
    }
    a = ir_vec_range(P, x, depth + 1);
    b = ir_vec_range(P, y, depth + 1);
    r = max ? (VecRange){MAX(a.lo, b.lo), MAX(a.hi, b.hi)} : (VecRange){MIN(a.lo, b.lo), MIN(a.hi, b.hi)};
    break;
  }
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    b = ir_vec_range(P, e->m.rhs, depth + 1);
    if (e->kind == ND_ADD) {
      r = (VecRange){a.lo + b.lo, a.hi + b.hi};
    } else if (e->kind == ND_SUB) {
      r = (VecRange){a.lo - b.hi, a.hi - b.lo};
    } else if (e->kind == ND_MUL) {
      // 32 ビットどうし（符号なしの最大どうしだけ 64 ビットの符号つきを超えるので、先に外す）
      if (a.hi > INT32_MAX && b.hi > INT32_MAX)
        return ty;
      int64_t p[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi};
      r = (VecRange){MIN(MIN(p[0], p[1]), MIN(p[2], p[3])), MAX(MAX(p[0], p[1]), MAX(p[2], p[3]))};
    } else if (a.lo < 0 || b.lo < 0) {
      if (e->kind != ND_BITAND || (a.lo < 0 && b.lo < 0))
        return ty;
      r = (VecRange){0, a.lo < 0 ? b.hi : a.hi};    // 負でないほうを超えない
    } else if (e->kind == ND_BITAND) {
      r = (VecRange){0, MIN(a.hi, b.hi)};
    } else {
      int64_t m = 1;
      while (m <= MAX(a.hi, b.hi))
        m *= 2;
      r = (VecRange){0, m - 1};
    }
    break;
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: case ND_NOT: case ND_LOGAND: case ND_LOGOR:
    return (VecRange){0, 1};
  case ND_SHR: case ND_SAR: case ND_SHL: case ND_DIV:
    if (!ir_vec_const_node(e->m.rhs, &k))
      return ty;
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    if (e->kind == ND_DIV) {
      if (k <= 0 || a.lo < 0)
        return ty;
      r = (VecRange){a.lo / k, a.hi / k};
    } else if (k < 0 || k > 31) {
      return ty;
    } else if (e->kind == ND_SHL) {
      if (a.lo < 0)
        return ty;
      r = (VecRange){a.lo << k, a.hi << k};     // 32 ビット << 31 まで
    } else {
      r = (VecRange){a.lo >> k, a.hi >> k};
    }
    break;
  default:
    return ty;
  }
  return ir_vec_within(r, ty) ? r : ty;
}
