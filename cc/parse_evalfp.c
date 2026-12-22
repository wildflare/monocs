// 構文解析: 浮動小数点と _BitInt の定数式

#include "parse_int.h"

long_double_t eval_fp_cast(long_double_t fval, Type *ty) {
  switch (ty->kind) {
  case TY_FLOAT:   return (float)fval;
  case TY_DOUBLE:  return (double)fval;
  case TY_LDOUBLE: return fval;
  }
  internal_error();
}

static void build_math_constant(Node *node, FPVal *fval) {
  switch (node->num.constant) {
  case MATH_CONSTANT_NANF:  fval->chunk[0] = 0x7FC00000; return;
  case MATH_CONSTANT_INFF:  fval->chunk[0] = 0x7F800000; return;
  case MATH_CONSTANT_NANSF: fval->chunk[0] = 0x7FA00000; return;
  case MATH_CONSTANT_NANS:  fval->chunk[0] = 0x7FF4000000000000; return;
  case MATH_CONSTANT_NANSL:
    fval->chunk[0] = 0xA000000000000000;
    fval->chunk[1] = 0x7FFF;
    return;
  }
  internal_error();
}

void eval_fp(Node *node, FPVal *fval) {
  while (node->kind == ND_CAST && node->ty->kind == node->m.lhs->ty->kind)
    node = node->m.lhs;

  if (node->kind == ND_NUM && node->num.constant) {
    if (fval)
      build_math_constant(node, fval);
    return;
  }

  long_double_t v = eval_double(node);
  if (fval) {
    switch (node->ty->kind) {
    case TY_FLOAT:   fval->f = (float)v; return;
    case TY_DOUBLE:  fval->d = (double)v; return;
    case TY_LDOUBLE: fval->ld = v; return;
    }
    internal_error();
  }
}

long_double_t eval_double(Node *node) {
  if (eval_recover && *eval_recover)
    return false;

  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;

  switch (node->kind) {
  case ND_ADD: return eval_fp_cast(eval_double(lhs) + eval_double(rhs), ty);
  case ND_SUB: return eval_fp_cast(eval_double(lhs) - eval_double(rhs), ty);
  case ND_MUL: return eval_fp_cast(eval_double(lhs) * eval_double(rhs), ty);
  case ND_DIV: {
    long_double_t lval = eval_double(lhs);
    long_double_t rval = eval_double(rhs);
    if (rval == 0 && !is_const_context())
      break;
    return eval_fp_cast(lval / rval, ty);
  }
  case ND_POS:  return eval_double(lhs);
  case ND_NEG:  return -eval_double(lhs);
  case ND_COND: {
    bool cond = eval(node->ctrl.cond);
    if (eval_strict) {
      long_double_t lval = eval_double(node->ctrl.then);
      long_double_t rval = eval_double(node->ctrl.els);
      return cond ? lval : rval;
    }
    return cond ? eval_double(node->ctrl.then) : eval_double(node->ctrl.els);
  }
  case ND_CAST:
    if (is_flonum(lhs->ty))
      return eval_fp_cast(eval_double(lhs), ty);

    if (is_integer(lhs->ty)) {
      int64_t val = eval(lhs);
      if (lhs->ty->size == 8 && lhs->ty->is_unsigned)
        return eval_fp_cast((uint64_t)val, ty);
      return eval_fp_cast(val, ty);
    }

    return eval_error(node);   // _BitInt からの変換は、定数として計算しない（実行時に）
  case ND_NUM:
    if (node->num.constant) {
      FPVal fval = {0};
      build_math_constant(node, &fval);

      switch (node->ty->kind) {
      case TY_FLOAT:   return fval.f;
      case TY_DOUBLE:  return fval.d;
      case TY_LDOUBLE: return fval.ld;
      }
      internal_error();
    }
    return node->num.fval;
  }

  char *data = eval_constexpr_data(node);
  if (data)
    return read_double_buf(data, ty);

  return eval_error(node);
}

static BitBuf *eval_bitint_binary(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs, *rhs = node->m.rhs;
  BitBuf *lval = eval_bitint(lhs);
  BitBuf *rval = eval_bitint(rhs);
  if (eval_recover && *eval_recover)
    return free(lval), free(rval), NULL;

  switch (node->kind) {
  case ND_BITAND: eval_bitint_bitand(ty->bit_cnt, lval, rval); break;
  case ND_BITOR:  eval_bitint_bitor(ty->bit_cnt, lval, rval); break;
  case ND_BITXOR: eval_bitint_bitxor(ty->bit_cnt, lval, rval); break;
  case ND_ADD:    eval_bitint_add(ty->bit_cnt, lval, rval); break;
  case ND_SUB:    eval_bitint_sub(ty->bit_cnt, lval, rval); break;
  case ND_MUL:    eval_bitint_mul(ty->bit_cnt, lval, rval); break;
  case ND_DIV:
  case ND_REM: {
    bool res = eval_bitint_to_bool(ty->bit_cnt, rval);
    if (!res)
      return (void *)eval_error2(node, "division by zero during constant evaluation");
    eval_bitint_div(ty->bit_cnt, lval, rval, ty->is_unsigned, node->kind == ND_DIV);
    break;
  }
  }
  return free(lval), rval;
}

static BitBuf *eval_bitint_shift(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs, *rhs = node->m.rhs;
  BitBuf *val = eval_bitint(lhs);
  uint64_t amount = eval(rhs);
  if (eval_recover && *eval_recover)
    return free(val), NULL;

  if (amount >= ty->bit_cnt)
    return (void *)eval_error2(rhs, "invalid shift amount");

  if (node->kind == ND_SHL)
    eval_bitint_shl(ty->bit_cnt, val, val, amount);
  else
    eval_bitint_shr(ty->bit_cnt, val, val, amount, ty->is_unsigned);
  return val;
}

static BitBuf *eval_bitint_cast(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  if (lhs->ty->kind == TY_BITINT) {
    BitBuf *val = eval_bitint(lhs);
    if (eval_recover && *eval_recover)
      return NULL;

    val = realloc(val, bitint_buffer_size(ty));
    if (ty->bit_cnt > lhs->ty->bit_cnt)
      eval_bitint_sign_ext(lhs->ty->bit_cnt, val, ty->bit_cnt, lhs->ty->is_unsigned);
    return val;
  }
  if (is_integer(lhs->ty)) {
    BitBuf *val = malloc(bitint_buffer_size(ty));
    val->as64 = eval(lhs);

    if (ty->bit_cnt > lhs->ty->size * 8)
      eval_bitint_sign_ext(lhs->ty->size * 8, val, ty->bit_cnt, lhs->ty->is_unsigned);
    return val;
  }
  return (void *)eval_error(node);   // 浮動小数点からの変換は、定数として計算しない（実行時に）
}

BitBuf *eval_bitint(Node *node) {
  if (eval_recover && *eval_recover)
    return NULL;

  Type *ty = node->ty;
  Node *lhs = node->m.lhs;

  switch (node->kind) {
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_REM:
    return eval_bitint_binary(node);
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    return eval_bitint_shift(node);
  case ND_BITNOT:
  case ND_POS:
  case ND_NEG: {
    BitBuf *val = eval_bitint(lhs);
    if (eval_recover && *eval_recover)
      return free(val), NULL;

    switch (node->kind) {
    case ND_BITNOT: eval_bitint_bitnot(ty->bit_cnt, val); break;
    case ND_NEG:    eval_bitint_neg(ty->bit_cnt, val); break;
    }
    return val;
  }
  case ND_COND: {
    bool cond = eval(node->ctrl.cond);
    if (eval_strict) {
      BitBuf *lval = eval_bitint(node->ctrl.then);
      BitBuf *rval = eval_bitint(node->ctrl.els);
      return cond ? (free(rval), lval) : (free(lval), rval);
    }
    return cond ? eval_bitint(node->ctrl.then) : eval_bitint(node->ctrl.els);
  }
  case ND_CAST:
    return eval_bitint_cast(node);
  case ND_NUM: {
    BitBuf *val = malloc(bitint_buffer_size(ty));
    memcpy(val, node->num.bitint_data, ty->size);
    return val;
  }
  }

  char *data = eval_constexpr_data(node);
  if (data) {
    BitBuf *val = malloc(bitint_buffer_size(ty));
    if (is_bitfield(node)) {
      memcpy(val, data, bitfield_footprint(node->m.member));
      eval_bitint_bitfield_load(ty->bit_cnt, val, val, node->m.member->bit_width,
                                node->m.member->bit_offset, ty->is_unsigned);
      return val;
    }
    memcpy(val, data, ty->size);
    return val;
  }

  return (void *)eval_error(node);
}
