// 構文解析: 宣言子（ポインタ・配列・関数）と型の名前

#include "parse_int.h"

static QualMask pointer_qualifiers(Token **rest, Token *tok);

Type *param_declarator(Type *basety, Type *ty, Token *tok, bool is_fndef) {
  QualMask arr_qual = 0;
  bool has_static = false;
  if (ty->kind == TY_ARRAY_INCMP) {
    Token *t = ty->tag;

    has_static = consume_tk(&t, t, TK_static);
    if (is_type_kw(t->kind)) {
      arr_qual = pointer_qualifiers(&t, t);
      if (!has_static)
        has_static = consume_tk(&t, t, TK_static);
    }
    ty->tag = t;
  }

  declarator3(basety, ty, !is_fndef, false);

  if (has_static)
    if ((ty->kind == TY_ARRAY && ty->array_len < 0) ||
        (ty->kind == TY_VLA && ty->vla_len_expr && ty->vla_len_expr->kind == ND_UNKNOWN))
      error_tok(tok, "'static' requires an array size");

  ty = add_qual(arr_qual, ptr_decay(ty), tok);

  if (ty->kind == TY_VOID || (ty->size < 0 && is_fndef))
    error_tok(tok, "invalid parameter type");

  return ty;
}

static void func_params(Token *tok, Type *fn_ty, bool is_def) {
  fn_ty->kind = TY_FUNC;

  if (tok->kind == TK_DOT3 && tok->next->kind == TK_RPAREN) {
    fn_ty->is_variadic = true;
    return;
  }
  if (tok->kind == TK_void && tok->next->kind == TK_RPAREN)
    return;

  if (tok->kind == TK_RPAREN) {
    if (opt_std < STD_C23)
      fn_ty->is_oldstyle = true;
    return;
  }

  if (is_typename(tok)) {
    enter_fn_scope(fn_ty);

    Obj head = {0};
    Obj *cur = &head;
    Node *expr = NULL;

    while (comma_list(&tok, &tok, TK_RPAREN, cur != &head)) {
      if (tok->kind == TK_DOT3) {
        fn_ty->is_variadic = true;
        skip_tk(tok->next, TK_RPAREN);
        break;
      }
      VarAttr attr = {0};
      Type *basety = declspec(&tok, tok, &attr, SC_REGISTER);

      if (is_def)
        chain_expr(&expr, calc_vla2(basety, tok, &attr));

      Token *name = NULL;
      Type *raw_ty = declarator2(&tok, tok, basety, &name);
      Type *param_ty = param_declarator(basety, raw_ty, tok, is_def);

      if (is_def)
        chain_expr(&expr, calc_vla(raw_ty, tok));

      cur = cur->param_next = new_param(NULL, param_ty);
      if (name)
        push_var_name(name, cur);
    }
    fn_ty->pre_calc = expr;
    fn_ty->param_list = head.param_next;
    leave_scope();
    return;
  }

  if (tok->kind == TK_IDENT) {
    fn_ty->is_oldstyle = true;

    Token *start = tok;
    if (!is_def) {
      while (comma_list(&tok, &tok, TK_RPAREN, tok != start))
        ident_tok(&tok, tok);
      return;
    }
    enter_fn_scope(fn_ty);

    Obj head = {0};
    Obj *cur = &head;
    while (comma_list(&tok, &tok, TK_RPAREN, tok != start)) {
      Token *name = ident_tok(&tok, tok);
      cur = cur->param_next = new_param(get_ident(&ast_arena, name), NULL);
    }
    fn_ty->param_list = head.param_next;
    leave_scope();
    return;
  }

  error_tok(tok, "expected function parameter");
}

static Node *array_dimension(Token *tok, bool let_star) {
  if (consume_tk(&tok, tok, TK_RBRACK))
    return NULL;

  if (tok->kind == TK_MUL && tok->next->kind == TK_RBRACK) {
    if (!let_star)
      error_tok(tok, "`[*]` not allowed here");
    return new_unknown(ty_size_t, tok);
  }
  Node *expr = assign(&tok, tok);
  skip_tk(tok, TK_RBRACK);
  return expr;
}

static void array_dimension2(Type *ty, Token *tok, Node *expr) {
  Type *basety = ty->base;
  if (basety->size < 0 || basety->kind == TY_VOID || basety->kind == TY_FUNC)
    error_tok(tok, "invalid array element type");

  if (!expr) {
    array_setty(ty, basety, -1);
    return;
  }

  if (!int_or_trunc_bitint(&expr, true))
    error_tok(expr->tok, "size of array not integer");

  int64_t array_len;
  if (is_const_expr_strict(expr, &array_len)) {
    if (array_len < 0)
      error_tok(expr->tok, "size of array is negative");
    if (basety->kind == TY_VLA) {
      vla_setty(ty, NULL, array_len);
      return;
    }
    array_setty(ty, basety, array_len);
    return;
  }
  vla_setty(ty, expr, 0);
  return;
}

static QualMask pointer_qualifiers(Token **rest, Token *tok) {
  QualMask qual = 0;
  for (;; tok = tok->next) {
    switch (tok->kind) {
    case TK_Atomic:   qual |= Q_ATOMIC; continue;
    case TK_const:    qual |= Q_CONST; continue;
    case TK_restrict: qual |= Q_RESTRICT; continue;
    case TK_volatile: qual |= Q_VOLATILE; continue;
    }
    break;
  }
  *rest = tok;
  return qual;
}

static Token *skip_bracket(Token *tok) {
  int level = 0;
  Token *start = tok;
  for (;;) {
    if (level == 0 && tok->kind == TK_RBRACK)
      break;

    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    if (tok->kind == TK_LBRACK)
      level++;
    else if (tok->kind == TK_RBRACK)
      level--;

    tok = tok->next;
  }
  return tok->next;
}

Token *skip_paren(Token *tok) {
  int level = 0;
  Token *start = tok;
  for (;;) {
    if (level == 0 && tok->kind == TK_RPAREN)
      break;

    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    if (tok->kind == TK_LPAREN)
      level++;
    else if (tok->kind == TK_RPAREN)
      level--;

    tok = tok->next;
  }
  return tok->next;
}

static Type *array_suffix(Token **rest, Token *tok, Type *ty) {
  Token *end = skip_bracket(tok);

  if (end->kind == TK_LBRACK)
    ty = array_suffix(&end, end->next, ty);
  *rest = end;

  Type *arr_ty = array_type(ty);
  arr_ty->kind = TY_ARRAY_INCMP;
  arr_ty->tag = tok;
  return arr_ty;
}

static Type *func_suffix(Token **rest, Token *tok, Type *ty) {
  *rest = skip_paren(tok);

  Type *fn_ty = func_type(TY_FUNC_INCMP, ty);
  fn_ty->tag = tok;
  return fn_ty;
}

static Type *type_suffix(Token **rest, Token *tok, Type *ty) {
  if (consume_tk(&tok, tok, TK_LBRACK))
    return array_suffix(rest, tok, ty);

  if (tok->kind == TK_LPAREN)
    return func_suffix(rest, tok->next, ty);

  *rest = tok;
  return ty;
}

Type *declarator2(Token **rest, Token *tok, Type *ty, Token **name_tok) {
  while (consume_tk(&tok, tok, TK_MUL)) {
    QualMask q = pointer_qualifiers(&tok, tok);
    ty = add_qual(q, pointer_to(ty), tok);
  }

  if (consume_tk(&tok, tok, TK_LPAREN)) {
    if (is_typename(tok) || tok->kind == TK_DOT3 || tok->kind == TK_RPAREN)
      return func_suffix(rest, tok, ty);

    ty = type_suffix(rest, skip_paren(tok), ty);
    return declarator2(&(Token *){0}, tok, ty, name_tok);
  }

  if (name_tok && tok->kind == TK_IDENT) {
    *name_tok = tok;
    tok = tok->next;
  }
  return type_suffix(rest, tok, ty);
}

void declarator3(Type *basety, Type *ty, bool let_star, bool is_fndef) {
  for (;;) {
    if (ty == basety)
      return;

    if (ty->kind == TY_PTR) {
      ty = ty->base;
      continue;
    }
    if (ty->kind == TY_FUNC_INCMP) {
      Token *tok = ty->tag;
      ty->tag = NULL;
      func_params(tok, ty, is_fndef);

      declarator3(basety, ty->return_ty, let_star, false);

      unqual_rtn_ty(ty, tok);
      return;
    }
    if (ty->kind == TY_ARRAY_INCMP) {
      Token *tok = ty->tag;
      ty->tag = NULL;
      Node *expr = array_dimension(tok, let_star);

      declarator3(basety, ty->base, let_star, false);

      array_dimension2(ty, tok, expr);
      return;
    }
    internal_error();
  }
}
