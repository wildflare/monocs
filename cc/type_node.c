// 型: 式の節に型を付ける（add_type）

#include "type_int.h"

// 足し算・引き算（ポインタの増減も）
static void type_addsub(Node *node) {
  add_type(node->m.lhs);
  add_type(node->m.rhs);
  if ((cx_involved(node->m.lhs->ty) || cx_involved(node->m.rhs->ty)) && cx_lower(node))
    return;
  Node *ptr = node->m.lhs->ty->base ? node->m.lhs
                                    : (node->m.rhs->ty->base ? node->m.rhs : NULL);
  if (ptr)
    node->ty = unqual(ptr->ty);
  else
    node->ty = usual_arith_conv(&node->m.lhs, &node->m.rhs);
}

// 比較
static void type_compare(Node *node) {
  add_type(node->m.lhs);
  add_type(node->m.rhs);
  if ((cx_involved(node->m.lhs->ty) || cx_involved(node->m.rhs->ty)) && cx_lower(node))
    return;
  node->ty = ty_eval_int;
  ptr_convert(&node->m.lhs);
  ptr_convert(&node->m.rhs);
  if ((is_ptr(node->m.lhs->ty) && is_ptr(node->m.rhs->ty)) ||
      (is_ptr(node->m.lhs->ty) && int_to_ptr(&node->m.rhs)) ||
      (is_ptr(node->m.rhs->ty) && int_to_ptr(&node->m.lhs)))
    return;
  usual_arith_conv(&node->m.lhs, &node->m.rhs);
}

// シフト
static void type_shift(Node *node) {
  add_int_type(node->m.lhs);
  add_int_type(node->m.rhs);
  if (node->m.rhs->ty->kind == TY_BITINT)
    node->m.rhs = new_cast(node->m.rhs, ty_ullong);
  int_promotion(&node->m.lhs);
  node->ty = unenum(unqual(node->m.lhs->ty));
}

// 条件演算子
static void type_cond(Node *node) {
  add_type(node->ctrl.cond);
  Node **lhs = &node->ctrl.then;
  Node **rhs = &node->ctrl.els;
  ptr_convert(lhs);
  ptr_convert(rhs);

  if ((*lhs)->ty->kind == TY_VOID || (*rhs)->ty->kind == TY_VOID)
    node->ty = ty_void;
  else if (is_ptr((*lhs)->ty) || is_ptr((*rhs)->ty))
    node->ty = unqual(cond_ptr_conv(lhs, rhs, &node->ctrl.cond));
  else if (!is_numeric((*lhs)->ty) &&
           (*lhs)->ty->size >= 0 &&
           is_compatible((*lhs)->ty, (*rhs)->ty))
    node->ty = unqual((*lhs)->ty);
  else
    node->ty = usual_arith_conv(lhs, rhs);
}

static void type_cas(Node *node) {
  add_type(node->cas.addr);
  add_type(node->cas.old_val);
  add_type(node->cas.new_val);
  node->cas.new_val = assign_cast(node->cas.addr->ty->base, node->cas.new_val);

  if (node->cas.addr->ty->base->size != node->cas.old_val->ty->base->size)
    error_tok(node->tok, "argument size match");
  node->ty = ty_bool;
}

void _add_type(Node *node) {
  // Done in wrapper macro
  // if (node->ty)
  // return;

  switch (node->kind) {
  case ND_NUM: {
    node->ty = ty_eval_int;
    return;
  }
  case ND_ADD:
  case ND_SUB:
    type_addsub(node);
    return;
  case ND_MUL:
  case ND_DIV:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    if ((cx_involved(node->m.lhs->ty) || cx_involved(node->m.rhs->ty)) && cx_lower(node))
      return;
    node->ty = usual_arith_conv(&node->m.lhs, &node->m.rhs);
    return;
  case ND_REM:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
    add_int_type(node->m.lhs);
    add_int_type(node->m.rhs);
    node->ty = usual_arith_conv(&node->m.lhs, &node->m.rhs);
    return;
  case ND_POS:
  case ND_NEG:
    add_type(node->m.lhs);
    if (cx_involved(node->m.lhs->ty) && cx_lower(node))
      return;
    if (!is_numeric(node->m.lhs->ty))
      error_tok(node->m.lhs->tok, "invalid operand");
    if (is_integer(node->m.lhs->ty))
      int_promotion(&node->m.lhs);
    node->ty = unenum(unqual(node->m.lhs->ty));
    return;
  case ND_ASSIGN:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->m.rhs = assign_cast(node->m.lhs->ty, node->m.rhs);
    node->ty = unqual(node->m.lhs->ty);
    return;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
    type_compare(node);
    return;
  case ND_NOT:
    add_type(node->m.lhs);
    node->ty = ty_eval_int;
    return;
  case ND_LOGOR:
  case ND_LOGAND:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->ty = ty_eval_int;
    return;
  case ND_BSWAP:
  case ND_RBIT:
  case ND_CLZ:
    add_type(node->m.lhs);
    return;   // 型は作ったときに決めてある（引数の型と同じ大きさの符号なし）
  case ND_BITNOT:
    add_type(node->m.lhs);
    if (cx_involved(node->m.lhs->ty) && cx_lower(node))
      return;
    add_int_type(node->m.lhs);
    int_promotion(&node->m.lhs);
    node->ty = unenum(unqual(node->m.lhs->ty));
    return;
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    type_shift(node);
    return;
  case ND_VAR: {
    node->ty = node->m.var->ty;
    return;
  }
  case ND_COND:
    type_cond(node);
    return;
  case ND_CHAIN:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->ty = node->m.rhs->ty;
    return;
  case ND_COMMA:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->ty = unqual(ptr_decay(node->m.rhs->ty));
    return;
  case ND_MEMBER:
    add_type(node->m.lhs);
    node->ty = node->m.member->ty;
    return;
  case ND_ADDR:
    add_type(node->m.lhs);
    node->ty = pointer_to(node->m.lhs->ty);
    return;
  case ND_DEREF:
    add_type(node->m.lhs);
    if (!node->m.lhs->ty->base)
      error_tok(node->tok, "invalid pointer dereference");

    node->ty = node->m.lhs->ty->base;
    return;
  case ND_FOR:
    if (node->ctrl.cond)
      add_type(node->ctrl.cond);
    add_type(node->ctrl.then);
    if (node->ctrl.for_init)
      add_type(node->ctrl.for_init);
    if (node->ctrl.for_inc)
      add_type(node->ctrl.for_inc);
    return;
  case ND_IF:
    add_type(node->ctrl.cond);
    add_type(node->ctrl.then);
    if (node->ctrl.els)
      add_type(node->ctrl.els);
    return;
  case ND_DO:
  case ND_SWITCH:
    add_type(node->ctrl.cond);
    add_type(node->ctrl.then);
    return;
  case ND_EXPR_STMT: {
    add_type(node->m.lhs);
    return;
  }
  case ND_BLOCK:
    for (Node *n = node->blk.body; n; n = n->next)
      add_type(n);
    break;
  case ND_ALLOCA:
  case ND_ALLOCA_ZINIT: {
    add_type(node->m.lhs);
  }
  case ND_LABEL_VAL: {
    node->ty = pointer_to(ty_void);
    return;
  }
  case ND_CAS:
    type_cas(node);
    return;
  case ND_EXCH:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->m.rhs = assign_cast(node->m.lhs->ty->base, node->m.rhs);
    node->ty = unqual(node->m.lhs->ty->base);
    return;
  case ND_VA_START:
    add_type(node->m.lhs);
    node->ty = ty_void;
    return;
  case ND_VA_COPY:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    node->ty = ty_void;
    return;
  case ND_CKD_ARITH:
    add_type(node->m.lhs);
    add_type(node->m.rhs);
    add_type(node->m.target);
    node->ty = ty_bool;
    return;
  case ND_NULL_EXPR:
  case ND_THREAD_FENCE:
  case ND_UNREACHABLE: {
    node->ty = ty_void;
    return;
  }
  case ND_POST_INCDEC:
  case ND_ARITH_ASSIGN: {
    node->ty = unqual(node->m.lhs->ty);
    return;
  }
  case ND_STMT_EXPR:
    for (Node *n = node->blk.body; n; n = n->next)
      add_type(n);
    if (node->blk.result)
      node->ty = unqual(ptr_decay(node->blk.result->m.lhs->ty));
    else
      node->ty = ty_void;
    return;
  case ND_FUNCALL: {
    internal_error();
    return;
  }
  }
}
