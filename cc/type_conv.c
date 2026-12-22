// 型: 変換と、演算の前の型合わせ

#include "type_int.h"

bool is_redundant_cast(Node *expr, Type *ty) {
  if (expr->kind != ND_CAST)
    return false;

  Type *ty2 = expr->ty;
  Type *ty3 = expr->m.lhs->ty;
  int sz = ty->size;
  int sz2 = ty2->size;
  int sz3 = ty3->size;

  if (is_integer(ty) && is_integer(ty2) && is_integer(ty3)) {
    if (ty3->kind == TY_BOOL)
      return true;
    if (ty2->kind == TY_BOOL)
      return false;
    if (ty->kind == TY_BOOL)
      return sz2 >= sz3;

    if (sz <= sz3)
      return sz <= sz2;
    if (sz <= sz2)
      return true;
    if (sz2 == sz3)
      return ty3->is_unsigned == ty2->is_unsigned;
    if (sz2 > sz3)
      return ty3->is_unsigned || !ty2->is_unsigned;
  }
  return false;
}

Node *assign_cast(Type *to_ty, Node *expr) {
  add_type(expr);

  if (is_ptr(to_ty)) {
    ptr_convert(&expr);
    if (is_ptr(expr->ty))
      return expr;
    if (is_null_ptr_constant(expr))
      return new_cast(expr, to_ty);
  } else if (is_compatible(to_ty, expr->ty)) {
    if (to_ty->kind != TY_VOID && to_ty->size >= 0)
      return expr;
  } else if (is_numeric(to_ty) && !cx_involved(expr->ty)) {
    return new_cast(expr, to_ty);
  } else if ((is_numeric(to_ty) || to_ty->kind == TY_BOOL || to_ty->is_complex) &&
             (is_numeric(expr->ty) || cx_involved(expr->ty))) {
    return new_cast(expr, to_ty);   // _Complex との代入（実部だけ・虚部 0）
  }
  error_tok(expr->tok, "invalid assignment");
}

static int int_rank(Type *t) {
  switch (t->kind) {
  case TY_BITINT:
  case TY_BOOL:
  case TY_CHAR:
  case TY_SHORT:    return 0;
  case TY_INT:      return 1;
  case TY_LONG:     return 2;
  case TY_LONGLONG: return 3;
  }
  internal_error();
}

bool is_null_ptr_constant(Node *node) {
  if (node->ty->kind == TY_NULLPTR)
    return true;

  if (node->kind == ND_CAST &&
      node->ty->kind == TY_PTR &&
      is_compatible2(node->ty->base, ty_void))
    node = node->m.lhs;

  if (node->ty->kind == TY_BITINT)
    return is_const_zero_bitint(node);

  int64_t val;
  return is_integer(node->ty) && is_const_expr_strict(node, &val) && val == 0;
}

void int_promotion(Node **node) {
  Type *ty = (*node)->ty;
  int bit_width;

  if (is_bitfield2(*node, &bit_width)) {
    if (ty->kind != TY_BITINT) {
      if (bit_width == (ty_int->size * 8) && ty->is_unsigned)
        ty = ty_uint;
      else if (bit_width <= (ty_int->size * 8))
        ty = ty_int;
    }
    *node = new_cast(*node, ty);
    return;
  }

  if (ty->kind == TY_BITINT)
    return;

  if (ty->size < ty_int->size) {
    *node = new_cast(*node, ty_int);
    return;
  }

  if (ty->size == ty_int->size && int_rank(ty) < int_rank(ty_int)) {
    if (ty->is_unsigned)
      *node = new_cast(*node, ty_uint);
    else
      *node = new_cast(*node, ty_int);
    return;
  }
}

static Type *cond_ptr_conv2(Type *ty1, Type *ty2, Node **cond, Obj **cond_var) {
  if (is_array(ty1)) {
    Type *base = cond_ptr_conv2(ty1->base, ty2->base, cond, cond_var);
    int64_t *len;
    if ((len = get_arr_len(ty1)) || (len = get_arr_len(ty2))) {
      if (base->kind == TY_VLA)
        return vla_of(base, NULL, *len);
      return array_of(base, *len);
    }
    if (ty1->vla_len_expr || ty2->vla_len_expr)
      return vla_cond_result_len(ty1, ty2, base, cond, cond_var);

    return array_of(base, -1);
  }
  if (ty1->kind == TY_PTR) {
    Type *newty = copy_type(ty1);
    newty->base = cond_ptr_conv2(ty1->base, ty2->base, cond, cond_var);
    return newty;
  }
  if (ty1->kind == TY_FUNC) {
    Type *newty = copy_type(ty1);
    newty->return_ty = cond_ptr_conv2(ty1->return_ty, ty2->return_ty, cond, cond_var);
    return newty;
  }
  return add_qual(ty2->qual, ty1, NULL);
}

Type *cond_ptr_conv(Node **lhs, Node **rhs, Node **cond) {
  Type *ty1 = (*lhs)->ty;
  Type *ty2 = (*rhs)->ty;

  if (is_ptr(ty1) && is_ptr(ty2)) {
    if (ty1->kind == TY_NULLPTR && ty2->kind == TY_NULLPTR)
      return ty_nullptr;

    if (ty1->kind == TY_PTR && is_null_ptr_constant(*rhs))
      return ty1;
    if (ty2->kind == TY_PTR && is_null_ptr_constant(*lhs))
      return ty2;

    if (ty1->base->kind == TY_VOID || ty2->base->kind == TY_VOID)
      return pointer_to(add_qual(ty1->base->qual | ty2->base->qual, ty_void, NULL));

    if (is_compatible(ty1->base, ty2->base))
      return pointer_to(cond_ptr_conv2(ty1->base, ty2->base, cond, &(Obj *){0}));

    return pointer_to(ty_void);
  }

  if (ty1->kind == TY_PTR && int_to_ptr(rhs))
    return ty1;
  if (ty2->kind == TY_PTR && int_to_ptr(lhs))
    return ty2;

  error_tok((is_ptr(ty1) ? *rhs : *lhs)->tok, "invalid operand");
}

static Type *get_common_type(Node **lhs, Node **rhs) {
  Type *ty1 = (*lhs)->ty;
  Type *ty2 = (*rhs)->ty;

  if (!is_numeric(ty1))
    error_tok((*lhs)->tok, "invalid operand");
  if (!is_numeric(ty2))
    error_tok((*rhs)->tok, "invalid operand");

  if (ty1->kind == TY_LDOUBLE || ty2->kind == TY_LDOUBLE)
    return ty_ldouble;
  if (ty1->kind == TY_DOUBLE || ty2->kind == TY_DOUBLE)
    return ty_double;
  if (ty1->kind == TY_FLOAT || ty2->kind == TY_FLOAT)
    return ty_float;

  int_promotion(lhs);
  int_promotion(rhs);
  ty1 = (*lhs)->ty;
  ty2 = (*rhs)->ty;

  int32_t sz1 = bit_size(ty1);
  int32_t sz2 = bit_size(ty2);
  if (sz1 != sz2)
    return sz1 > sz2 ? ty1 : ty2;

  int rnk1 = int_rank(ty1);
  int rnk2 = int_rank(ty2);
  if (rnk1 == rnk2)
    return ty1->is_unsigned ? ty1 : ty2;

  Type *rnk_ty = rnk1 > rnk2 ? ty1 : ty2;

  if (ty1->is_unsigned == ty2->is_unsigned)
    return rnk_ty;

  switch (rnk_ty->kind) {
  case TY_INT:      return ty_uint;
  case TY_LONG:     return ty_ulong;
  case TY_LONGLONG: return ty_ullong;
  }
  internal_error();
}

Type *unenum(Type *ty) {
  if (ty->is_enum) {
    switch (ty->kind) {
    case TY_INT:      return ty->is_unsigned ? ty_uint : ty_int;
    case TY_LONG:     return ty->is_unsigned ? ty_ulong : ty_long;
    case TY_LONGLONG: return ty->is_unsigned ? ty_ullong : ty_llong;
    default: {
      ty = copy_type(ty);
      ty->is_enum = false;
    }
    }
  }
  return ty;
}

// 片方が _Complex のときの共通の型（要素は大きいほうの浮動小数点の型。整数は要素の型へ）
Type *cx_common_type(Type *t1, Type *t2) {
  Type *e1 = t1->is_complex ? t1->members->ty : t1;
  Type *e2 = t2->is_complex ? t2->members->ty : t2;
  Type *e;
  if (!is_flonum(e1))
    e = e2;
  else if (!is_flonum(e2))
    e = e1;
  else
    e = e1->size >= e2->size ? e1 : e2;
  return complex_type(e, NULL);
}

Type *usual_arith_conv(Node **lhs, Node **rhs) {
  add_type(*lhs);
  add_type(*rhs);
  if (cx_involved((*lhs)->ty) || cx_involved((*rhs)->ty)) {
    if (!(cx_involved((*lhs)->ty) || is_numeric((*lhs)->ty)) ||
        !(cx_involved((*rhs)->ty) || is_numeric((*rhs)->ty)))
      error_tok((*lhs)->tok, "invalid operands");
    Type *cty = cx_common_type((*lhs)->ty, (*rhs)->ty);
    *lhs = new_cast(*lhs, cty);
    *rhs = new_cast(*rhs, cty);
    return cty;
  }
  Type *ty = unenum(unqual(get_common_type(lhs, rhs)));
  cast_if_not(ty, lhs);
  cast_if_not(ty, rhs);
  return ty;
}
