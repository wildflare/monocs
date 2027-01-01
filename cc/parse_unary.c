// 構文解析: 単項・後置の演算と関数呼び出し

#include "parse_int.h"

static Node *funcall(Token **rest, Token *tok, Node *fn);

static Type *sizeof_arg(Token **rest, Token *tok, Node **expr) {
  Type *ty;
  VarAttr attr = {0};
  if (is_typename_paren(rest, tok, &ty, &attr)) {
    *expr = attr.typeof_vm_expr;
    return ty;
  }
  *expr = unary(rest, tok);
  add_type(*expr);
  return (*expr)->ty;
}

static Node *alignof_expr(Token **rest, Token *tok) {
  Type *ty;
  VarAttr attr = {0};
  int attr_align = 0;
  if (is_typename_paren(rest, tok->next, &ty, &attr)) {
    attr_align = attr.align;
  } else {
    Node *node = unary(rest, tok->next);
    switch (node->kind) {
    case ND_MEMBER:
      return new_size_t(MAX(node->m.member->ty->align, node->m.member->alt_align), tok);
    case ND_VAR:
      return new_size_t(node->m.var->alt_align ? node->m.var->alt_align
                                               : node->m.var->ty->align,
                        tok);
    }
    add_type(node);
    ty = node->ty;
  }
  ty = get_elem(ty);
  if (ty->size < 0)
    error_tok(tok, "alignof applied to incomplete type");
  return new_size_t(MAX(ty->align, attr_align), tok);
}

static Node *countof_expr(Token **rest, Token *tok) {
  Node *expr = NULL;
  Type *ty = sizeof_arg(rest, tok->next, &expr);

  if (ty->kind == TY_VLA) {
    if (!ty->vla_len_expr)
      expr = NULL;
    chain_expr(&expr, vla_count(ty, tok));
    return expr;
  }
  if (ty->kind == TY_ARRAY) {
    if (ty->size < 0)
      error_tok(tok, "countof applied to incomplete array");
    return new_size_t(ty->array_len, tok);
  }
  error_tok(tok, "countof applied to non-array type");
}

static Node *sizeof_expr(Token **rest, Token *tok) {
  Node *expr = NULL;
  Type *ty = sizeof_arg(rest, tok->next, &expr);

  if (ty->kind == TY_VLA) {
    chain_expr(&expr, vla_size(ty, tok));
    return expr;
  }
  if (ty->is_flexible && ty->origin)
    ty = ty->origin;
  if (ty->size < 0)
    error_tok(tok, "sizeof applied to incomplete type");
  return new_size_t(ty->size, tok);
}

// ( の次から: キャスト・複合リテラル・文の式・括弧の式
static Node *paren_expr(Token **rest, Token *tok) {
  if (is_typename(tok)) {
    Type *ty;
    VarAttr attr = {0};
    if (is_typename_paren2(&tok, tok, &ty, &attr)) {
      // Casts
      Node *calc = calc_vla2(ty, tok, &attr);
      Node *node = new_cast(unary(rest, tok), ty);
      node->is_nonlval = true;
      if (calc)
        return new_binary(ND_COMMA, calc, node, tok);
      return node;
    }

    Node *node = compound_literal(&tok, tok);
    return postfix(node, rest, tok);
  }

  if (tok->kind == TK_LCURLY) {
    if (!fnctx)
      error_tok(tok, "statement expression not in a function");

    Node *node = compound_stmt(&tok, tok->next, ND_STMT_EXPR);
    return postfix(node, rest, skip_tk(tok, TK_RPAREN));
  }

  Node *node = expression(&tok, tok);
  return postfix(node, rest, skip_tk(tok, TK_RPAREN));
}

Node *unary(Token **rest, Token *tok) {
  if (tok->kind == TK_IDENT && (equal(tok, "__real__") || equal(tok, "__imag__") ||
                                equal(tok, "__real") || equal(tok, "__imag")))
    return cx_real_imag(unary(rest, tok->next), tok->loc[2] == 'i', tok);

  if (tok->kind == TK_ADD)
    return new_unary(ND_POS, unary(rest, tok->next), tok);

  if (tok->kind == TK_SUB)
    return new_unary(ND_NEG, unary(rest, tok->next), tok);

  if (tok->kind == TK_AND) {
    Node *lhs = unary(rest, tok->next);
    if (is_bitfield(lhs))
      error_tok(tok, "cannot take address of bitfield");
    return new_unary(ND_ADDR, lhs, tok);
  }

  if (tok->kind == TK_MUL) {
    // [https://www.sigbus.info/n1570#6.5.3.2p4] This is an oddity
    // in the C spec, but dereferencing a function shouldn't do
    // anything. If foo is a function, `*foo`, `**foo` or `*****foo`
    // are all equivalent to just `foo`.
    Node *node = unary(rest, tok->next);
    add_type(node);
    if (node->ty->kind == TY_FUNC)
      return node;
    return new_unary(ND_DEREF, node, tok);
  }

  if (tok->kind == TK_NOT)
    return new_unary(ND_NOT, cond_cast(unary(rest, tok->next)), tok);

  if (tok->kind == TK_BITNOT)
    return new_unary(ND_BITNOT, unary(rest, tok->next), tok);

  // Read ++i as i+=1
  if (tok->kind == TK_ADD2) {
    Node *node = unary(rest, tok->next);
    chk_assignable(node);
    return arith_assign_addsub(ND_ADD, node, new_num(1, tok), tok);
  }

  // Read --i as i-=1
  if (tok->kind == TK_SUB2) {
    Node *node = unary(rest, tok->next);
    chk_assignable(node);
    return arith_assign_addsub(ND_SUB, node, new_num(1, tok), tok);
  }

  // [GNU] labels-as-values
  if (tok->kind == TK_AND2) {
    if (!fnctx)
      error_tok(tok, "lable-as-value not in a function");

    Node *node = new_node(ND_LABEL_VAL, ident_tok(rest, tok->next));
    push_goto(node);

    fnctx->dont_dealloc_vla = true;
    return node;
  }

  if (tok->kind == TK_alignof)
    return alignof_expr(rest, tok);

  if (tok->kind == TK_Countof)
    return countof_expr(rest, tok);

  if (tok->kind == TK_sizeof)
    return sizeof_expr(rest, tok);

  if (tok->kind == TK_static_assert) {
    eval_static_assert(rest, tok->next);
    return new_node(ND_NULL_EXPR, tok);
  }

  if (tok->kind == TK_LPAREN)
    return paren_expr(rest, tok->next);

  Node *node = primary(&tok, tok);
  return postfix(node, rest, tok);
}

Node *postfix(Node *node, Token **rest, Token *tok) {
  for (;;) {
    if (tok->kind == TK_LPAREN) {
      node = funcall(&tok, tok->next, node);
      continue;
    }

    if (tok->kind == TK_LBRACK) {
      // x[y] is short for *(x+y)
      Token *start = tok;
      Node *idx = expression(&tok, tok->next);
      tok = skip_tk(tok, TK_RBRACK);
      node = new_unary(ND_DEREF, new_add(node, idx, start), start);
      continue;
    }

    if (tok->kind == TK_DOT) {
      node = struct_ref(node, ident_tok(&tok, tok->next));
      continue;
    }

    if (tok->kind == TK_ARROW) {
      // x->y is short for (*x).y
      node = new_unary(ND_DEREF, node, tok);
      node = struct_ref(node, ident_tok(&tok, tok->next));
      continue;
    }

    if (tok->kind == TK_ADD2) {
      chk_assignable(node);
      node = new_inc_dec(node, tok, 1);
      tok = tok->next;
      continue;
    }

    if (tok->kind == TK_SUB2) {
      chk_assignable(node);
      node = new_inc_dec(node, tok, -1);
      tok = tok->next;
      continue;
    }

    *rest = tok;
    return node;
  }
}

static Node *funcall(Token **rest, Token *tok, Node *fn) {
  Type *ty = get_func_ty(fn);

  if (fn->kind == ND_VAR && fn->m.var->returns_twice)
    fnctx->fn->dont_reuse_stk = true;

  Obj *param = ty->is_oldstyle ? NULL : ty->param_list;

  Obj head = {0};
  Obj *cur = &head;

  enter_tmp_scope();

  while (comma_list(rest, &tok, TK_RPAREN, cur != &head)) {
    Node *arg = assign(&tok, tok);
    add_type(arg);

    if (param) {
      arg = assign_cast(param->ty, arg);

      param = param->param_next;
    } else {
      if (!ty->is_variadic && !ty->is_oldstyle) {
        if (fn->kind == ND_VAR)
          error_tok(tok, "too many arguments to function '%s' (it takes %d)", fn->m.var->name,
                    param_count(ty));
        error_tok(tok, "too many arguments");
      }

      if (is_integer(arg->ty) && arg->ty->size < ty_int->size)
        arg = new_cast(arg, ty_int);
      else if (arg->ty->kind == TY_FLOAT)
        arg = new_cast(arg, ty_double);
      else
        ptr_convert(&arg);
    }
    cur = cur->param_next = alloc_ast_var(arg->ty);
    cur->arg_expr = arg;
  }
  if (param) {
    if (fn->kind == ND_VAR)
      error_tok(tok, "too few arguments to function '%s' (it takes %d)", fn->m.var->name,
                param_count(ty));
    error_tok(tok, "too few arguments");
  }

  Node *node = new_node(ND_FUNCALL, tok);
  node->call.expr = fn;
  note_call(fn);
  node->ty = ty->return_ty;
  node->call.args = head.param_next;
  node->is_nonlval = true;

  prepare_funcall(node, scope);
  leave_scope();

  // If a function returns a struct, it is caller's responsibility
  // to allocate a space for the return value.
  if (node->ty->kind == TY_STRUCT ||
      node->ty->kind == TY_UNION ||
      (node->ty->kind == TY_BITINT && bitint_rtn_need_copy(node->ty->bit_cnt)))
    node->call.rtn_buf = new_lvar(node->ty);
  return node;
}
