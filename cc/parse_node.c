// 構文解析: 節を作る、型の変換

#include "parse_int.h"

Node *new_node(NodeKind kind, Token *tok) {
  Node *node = arena_calloc(&ast_arena, sizeof(Node));
  node->kind = kind;
  node->tok = tok;
  return node;
}

Node *new_var_node(Obj *var, Token *tok) {
  Node *node = new_node(ND_VAR, tok);
  node->m.var = var;
  return node;
}

static bool invalid_cast(Node *node, Type *to) {
  if (is_decay_ty(to))
    return true;
  if (node->ty->size < 0 && node->ty->kind != TY_ARRAY)
    return true;

  if (to->kind == TY_NULLPTR)
    return !is_null_ptr_constant(node);

  if (node->ty->kind == TY_NULLPTR) {
    switch (to->kind) {
    case TY_VOID:
    case TY_BOOL:
    case TY_PTR:  return false;
    }
    return true;
  }

  if (to->kind != TY_VOID) {
    if (node->ty->kind == TY_VOID)
      return true;
    if (node->ty->kind == TY_STRUCT || node->ty->kind == TY_UNION)
      return !is_compatible(node->ty, to);
    if (to->kind == TY_STRUCT || to->kind == TY_UNION)
      return true;
  }
  if ((node->ty->base && is_flonum(to)) || (is_flonum(node->ty) && to->base))
    return true;

  return false;
}

Node *new_cast(Node *expr, Type *ty) {
  add_type(expr);
  ty = unqual(ty);

  if (ty->kind != TY_VOID && (ty->is_complex || cx_involved(expr->ty)))
    return cx_convert(expr, ty);

  if (invalid_cast(expr, ty))
    error_tok(expr->tok, "invalid cast");

  Node tmp_node = {.kind = ND_CAST, .tok = expr->tok, .m.lhs = expr, .ty = ty};
  if (opt_optimize) {
    int64_t val = 0;
    if (is_integer(ty) && is_const_expr_strict(&tmp_node, &val)) {
      expr->kind = ND_NUM;
      expr->num.val = val;
      expr->ty = ty;
      return expr;
    }

    if (is_redundant_cast(expr, ty)) {
      expr->ty = ty;
      return expr;
    }
  }
  Node *node = arena_malloc(&ast_arena, sizeof(Node));
  *node = tmp_node;
  return node;
}

Node *cond_cast(Node *expr) {
  switch (expr->kind) {
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
  case ND_LOGAND:
  case ND_LOGOR:
  case ND_NOT:    return expr;
  }
  ptr_convert(&expr);
  return new_cast(expr, ty_bool);
}
