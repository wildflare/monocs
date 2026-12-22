// 型（type.c・type_*.c）の中だけの宣言
//
//   type.c         組み込みの型、型を作る・調べる
//   type_compat.c  型が合うか
//   type_conv.c    変換と、演算の前の型合わせ
//   type_node.c    式の節に型を付ける（add_type）
#pragma once

#include "slimcc.h"

// type.c
bool is_bitfield2(Node *node, int *width);

// type_conv.c
void int_promotion(Node **node);
Type *cond_ptr_conv(Node **lhs, Node **rhs, Node **cond);
Type *unenum(Type *ty);
Type *usual_arith_conv(Node **lhs, Node **rhs);

static inline void cast_if_not(Type *ty, Node **node) {
  if ((*node)->ty != ty)
    *node = new_cast(*node, ty);
}

static inline bool int_to_ptr(Node **node) {
  if (is_int_class((*node)->ty)) {
    *node = new_cast(*node, pointer_to(ty_void));
    return true;
  }
  return false;
}

static inline int64_t *get_arr_len(Type *ty) {
  if ((ty->kind == TY_ARRAY && ty->array_len >= 0) ||
      (ty->kind == TY_VLA && !ty->vla_len_expr))
    return &ty->array_len;
  return NULL;
}

static inline void add_int_type(Node *node) {
  add_type(node);
  if (!is_int_class(node->ty))
    error_tok(node->tok, "invalid operand");
}
