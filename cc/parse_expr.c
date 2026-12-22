// 構文解析: 代入・条件・二項演算

#include "parse_int.h"

typedef enum {
  PCD_MUL,
  PCD_ADD,
  PCD_SHFT,
  PCD_CMP,
  PCD_EQ,
  PCD_BITAND,
  PCD_XOR,
  PCD_BITOR,
  PCD_LOGAND,
  PCD_LOGOR,
} Preced;

static Node *binary(Token **rest, Token *tok, Preced stop);
static bool addsub_overload(Node **lhs, Node **rhs);
static Node *new_sub(Node *lhs, Node *rhs, Token *tok);

static Node *atomic_op(NodeKind kind, Node *lhs, Node *rhs, Token *tok, bool return_old) {
  // ({
  //   T *addr = &obj; T old = *addr; T new;
  //   do {
  //    new = old op val;
  //   } while (!atomic_compare_exchange_strong(addr, &old, new));
  //
  //   return_old ? old : new;
  // })
  Node head = {0};
  Node *cur = &head;

  add_type(lhs);
  add_type(rhs);
  Obj *addr = new_lvar(pointer_to(lhs->ty));
  Obj *val = new_lvar(rhs->ty);
  Obj *old = new_lvar(lhs->ty);
  Obj *new = new_lvar(lhs->ty);

  cur = cur->next = new_unary(ND_EXPR_STMT,
                              new_binary(ND_ASSIGN, new_var_node(addr, tok),
                                         new_unary(ND_ADDR, lhs, tok), tok),
                              tok);

  cur = cur->next = new_unary(ND_EXPR_STMT,
                              new_binary(ND_ASSIGN, new_var_node(val, tok), rhs, tok), tok);

  cur = cur->next = new_unary(ND_EXPR_STMT,
                              new_binary(ND_ASSIGN, new_var_node(old, tok),
                                         new_unary(ND_DEREF, new_var_node(addr, tok), tok),
                                         tok),
                              tok);

  Node *loop = new_node(ND_DO, tok);
  loop->ctrl.then = new_unary(ND_EXPR_STMT,
                              new_binary(ND_ASSIGN, new_var_node(new, tok),
                                         new_binary(kind, new_var_node(old, tok),
                                                    new_var_node(val, tok), tok),
                                         tok),
                              tok);

  Node *cas = new_node(ND_CAS, tok);
  cas->cas.addr = new_var_node(addr, tok);
  cas->cas.old_val = new_unary(ND_ADDR, new_var_node(old, tok), tok);
  cas->cas.new_val = new_var_node(new, tok);

  loop->ctrl.cond = new_unary(ND_NOT, cas, tok);
  cur = cur->next = loop;

  if (return_old)
    cur = cur->next = new_unary(ND_EXPR_STMT, new_var_node(old, tok), tok);
  else
    cur = cur->next = new_unary(ND_EXPR_STMT, new_var_node(new, tok), tok);

  Node *node = new_node(ND_STMT_EXPR, tok);
  node->blk.body = head.next;
  node->blk.result = cur;
  return node;
}

Node *atomic_builtin_op(Token **rest, Token *tok, bool return_old) {
  Token *start = tok;
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *obj = new_unary(ND_DEREF, nonvoid_ptr(&tok, tok), start);
  tok = skip_tk(tok, TK_COMMA);
  Node *val = assign(&tok, tok);
  if (consume_tk(&tok, tok, TK_COMMA))
    ident_tok(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);

  const char *loc = start->loc + 23;
  int len = start->len - 23;

  NodeKind kind;
  if (equal_substr(loc, len, "add") && addsub_overload(&obj, &val))
    kind = ND_ADD;
  else if (equal_substr(loc, len, "sub") && addsub_overload(&obj, &val))
    kind = ND_SUB;
  else if (equal_substr(loc, len, "and"))
    kind = ND_BITAND;
  else if (equal_substr(loc, len, "or"))
    kind = ND_BITOR;
  else if (equal_substr(loc, len, "xor"))
    kind = ND_BITXOR;
  else
    error_tok(start, "unsupported atomic op");

  return atomic_op(kind, obj, val, start, return_old);
}

static Node *arith_assign(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
  add_type(lhs);
  add_type(rhs);
  if (cx_involved(lhs->ty) || cx_involved(rhs->ty))
    return cx_arith_assign(kind, lhs, rhs, tok);
  if (lhs->ty->qual & Q_ATOMIC) {
    Node *node = atomic_op(kind, lhs, rhs, tok, false);
    node->is_nonlval = true;
    return node;
  }
  Node *node = new_binary(ND_ARITH_ASSIGN, lhs, rhs, tok);
  node->arith_kind = kind;
  node->is_nonlval = true;
  return node;
}

Node *arith_assign_addsub(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
  if (!addsub_overload(&lhs, &rhs))
    error_tok(rhs->tok, "invalid operand");

  return arith_assign(kind, lhs, rhs, tok);
}

Node *new_inc_dec(Node *lhs, Token *tok, int addend) {
  if (opt_optimize &&
      !(lhs->ty->qual & Q_ATOMIC) &&
      lhs->ty->kind != TY_BOOL &&
      !is_bitfield(lhs) &&
      !is_flonum(lhs->ty)) {
    Type *ty = lhs->ty;
    Node *node = arith_assign_addsub(ND_ADD, lhs, new_num(addend, tok), tok);
    return new_cast(new_add(node, new_num(-addend, tok), tok), ty);
  }

  Node *rhs = new_num(addend, tok);
  if (!addsub_overload(&lhs, &rhs))
    error_tok(tok, "invalid operand");

  if (lhs->ty->qual & Q_ATOMIC)
    return atomic_op(ND_ADD, lhs, rhs, tok, true);

  return new_binary(ND_POST_INCDEC, lhs, rhs, tok);
}

void chk_assignable(Node *node) {
  add_type(node);
  if (node->is_nonlval ||
      (node->ty->qual & Q_CONST) ||
      node->ty->has_const_member ||
      is_decay_ty(node->ty))
    error_tok(node->tok, "operand unassignable");
}

Node *assign(Token **rest, Token *tok) {
  Node *node = conditional(&tok, tok);

  TokenKind tk = tok->kind;
  if (TK_EQ <= tk && tk <= TK_RANGLE2_EQ) {
    chk_assignable(node);

    Node *rhs = assign(rest, tok->next);

    switch (tk) {
    case TK_EQ:
      // Convert A = B to (tmp = B, atomic_exchange(&A, tmp), tmp)
      if (node->ty->qual & Q_ATOMIC) {
        Node *tmp = new_var_node(new_lvar(node->ty->origin), tok);
        Node *expr = new_binary(ND_ASSIGN, tmp, rhs, tok);
        chain_expr(&expr, new_binary(ND_EXCH, new_unary(ND_ADDR, node, tok), tmp, tok));
        chain_expr(&expr, tmp);
        expr->is_nonlval = true;
        return expr;
      }

      node = new_binary(ND_ASSIGN, node, rhs, tok);
      node->is_nonlval = true;
      return node;
    case TK_ADD_EQ:     return arith_assign_addsub(ND_ADD, node, rhs, tok);
    case TK_SUB_EQ:     return arith_assign_addsub(ND_SUB, node, rhs, tok);
    case TK_MUL_EQ:     return arith_assign(ND_MUL, node, rhs, tok);
    case TK_DIV_EQ:     return arith_assign(ND_DIV, node, rhs, tok);
    case TK_REM_EQ:     return arith_assign(ND_REM, node, rhs, tok);
    case TK_AND_EQ:     return arith_assign(ND_BITAND, node, rhs, tok);
    case TK_OR_EQ:      return arith_assign(ND_BITOR, node, rhs, tok);
    case TK_XOR_EQ:     return arith_assign(ND_BITXOR, node, rhs, tok);
    case TK_LANGLE2_EQ: return arith_assign(ND_SHL, node, rhs, tok);
    case TK_RANGLE2_EQ:
      return arith_assign(node->ty->is_unsigned ? ND_SHR : ND_SAR, node, rhs, tok);
    }
    internal_error();
  }

  *rest = tok;
  return node;
}

static Node *vla_cond_result_len2(Type *ty) {
  if (!ty->vla_len_expr)
    return NULL;
  if (!ty->vla_len_val)
    internal_error();
  return new_var_node(ty->vla_len_val, ty->vla_len_expr->tok);
}

Type *vla_cond_result_len(Type *ty1, Type *ty2, Type *base, Node **cond, Obj **cond_var) {
  if (is_const_context())
    return vla_of(base, new_unknown(ty_size_t, (*cond)->tok), 0);

  Node *len1 = vla_cond_result_len2(ty1);
  Node *len2 = vla_cond_result_len2(ty2);

  if (!len1 + !len2 == 1)
    return vla_of(base, len1 ? len1 : len2, 0);

  if (!*cond_var) {
    int64_t val;
    if (is_const_expr(*cond, &val))
      return vla_of(base, val ? len1 : len2, 0);

    *cond_var = new_lvar2(ty_bool, base_scope());
    *cond = new_binary(ND_ASSIGN, new_var_node(*cond_var, (*cond)->tok), *cond,
                       (*cond)->tok);
    add_type(*cond);
  }
  Node *node = new_node(ND_COND, (*cond)->tok);
  node->ctrl.cond = new_var_node(*cond_var, (*cond)->tok);
  node->ctrl.then = len1;
  node->ctrl.els = len2;
  return vla_of(base, node, 0);
}

Node *conditional(Token **rest, Token *tok) {
  Node *cond = binary(&tok, tok, PCD_LOGOR);

  if (tok->kind != TK_QMARK) {
    *rest = tok;
    return cond;
  }
  Node *node = new_node(ND_COND, tok);
  node->is_nonlval = true;

  if (!consume_tk(&tok, tok->next, TK_COLON)) {
    node->ctrl.then = expression(&tok, tok->next);
    tok = skip_tk(tok, TK_COLON);
  }
  node->ctrl.els = conditional(rest, tok);

  if (node->ctrl.then) {
    node->ctrl.cond = cond_cast(cond);
    return node;
  }
  int64_t val;
  Node n = *cond;
  if (is_const_expr(cond_cast(&n), &val)) {
    node->ctrl.cond = new_boolean(!!val, cond->tok);
    node->ctrl.then = cond;
    return node;
  }
  add_type(cond);
  enter_tmp_scope();
  Obj *var = new_lvar(cond->ty);
  node->ctrl.cond = cond_cast(new_binary(ND_ASSIGN, new_var_node(var, cond->tok), cond,
                                         tok));
  node->ctrl.then = new_var_node(var, cond->tok);
  leave_scope();
  return node;
}

static Node *binary(Token **rest, Token *tok, Preced stop) {
  Node *node = unary(&tok, tok);

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_MUL) {
      node = new_binary(ND_MUL, node, unary(&tok, tok->next), start);
      continue;
    }
    if (tok->kind == TK_DIV) {
      node = new_binary(ND_DIV, node, unary(&tok, tok->next), start);
      continue;
    }
    if (tok->kind == TK_REM) {
      node = new_binary(ND_REM, node, unary(&tok, tok->next), start);
      continue;
    }
    if (stop == PCD_MUL)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_ADD) {
      node = new_add(node, binary(&tok, tok->next, PCD_MUL), start);
      continue;
    }
    if (tok->kind == TK_SUB) {
      node = new_sub(node, binary(&tok, tok->next, PCD_MUL), start);
      continue;
    }
    if (stop == PCD_ADD)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_LANGLE2) {
      node = new_binary(ND_SHL, node, binary(&tok, tok->next, PCD_ADD), start);
      continue;
    }
    if (tok->kind == TK_RANGLE2) {
      add_type(node);
      if (node->ty->is_unsigned)
        node = new_binary(ND_SHR, node, binary(&tok, tok->next, PCD_ADD), start);
      else
        node = new_binary(ND_SAR, node, binary(&tok, tok->next, PCD_ADD), start);
      continue;
    }
    if (stop == PCD_SHFT)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_LANGLE) {
      node = new_binary(ND_LT, node, binary(&tok, tok->next, PCD_SHFT), start);
      continue;
    }
    if (tok->kind == TK_LANGLE_EQ) {
      node = new_binary(ND_LE, node, binary(&tok, tok->next, PCD_SHFT), start);
      continue;
    }
    if (tok->kind == TK_RANGLE) {
      node = new_binary(ND_GT, node, binary(&tok, tok->next, PCD_SHFT), start);
      continue;
    }
    if (tok->kind == TK_RANGLE_EQ) {
      node = new_binary(ND_GE, node, binary(&tok, tok->next, PCD_SHFT), start);
      continue;
    }
    if (stop == PCD_CMP)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_EQ2) {
      node = new_binary(ND_EQ, node, binary(&tok, tok->next, PCD_CMP), start);
      continue;
    }
    if (tok->kind == TK_NOT_EQ) {
      node = new_binary(ND_NE, node, binary(&tok, tok->next, PCD_CMP), start);
      continue;
    }
    if (stop == PCD_EQ)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_AND) {
      node = new_binary(ND_BITAND, node, binary(&tok, tok->next, PCD_EQ), start);
      continue;
    }
    if (stop == PCD_BITAND)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_XOR) {
      node = new_binary(ND_BITXOR, node, binary(&tok, tok->next, PCD_BITAND), start);
      continue;
    }
    if (stop == PCD_XOR)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_OR) {
      node = new_binary(ND_BITOR, node, binary(&tok, tok->next, PCD_XOR), start);
      continue;
    }
    if (stop == PCD_BITOR)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_AND2) {
      node = new_binary(ND_LOGAND, cond_cast(node),
                        cond_cast(binary(&tok, tok->next, PCD_BITOR)), start);
      continue;
    }
    if (stop == PCD_LOGAND)
      return *rest = tok, node;
    break;
  }

  for (;;) {
    Token *start = tok;
    if (tok->kind == TK_OR2) {
      node = new_binary(ND_LOGOR, cond_cast(node),
                        cond_cast(binary(&tok, tok->next, PCD_LOGAND)), start);
      continue;
    }
    break;
  }
  *rest = tok;
  return node;
}

static bool addsub_overload(Node **lhs, Node **rhs) {
  ptr_convert(lhs);
  ptr_convert(rhs);

  if ((cx_involved((*lhs)->ty) || is_numeric((*lhs)->ty)) &&
      (cx_involved((*rhs)->ty) || is_numeric((*rhs)->ty)))
    return true;

  if (is_numeric((*lhs)->ty) && is_numeric((*rhs)->ty))
    return true;

  if ((*lhs)->ty->base && int_or_trunc_bitint(rhs, false)) {
    Node *sz = ptr_base_size((*lhs)->ty, (*lhs)->tok);
    *rhs = new_binary(ND_MUL, sz, *rhs, (*rhs)->tok);
    return true;
  }

  return false;
}

Node *new_add(Node *lhs, Node *rhs, Token *tok) {
  if (addsub_overload(&lhs, &rhs))
    return new_binary(ND_ADD, lhs, rhs, tok);

  if (int_or_trunc_bitint(&lhs, false) && rhs->ty->base) {
    Node *sz = ptr_base_size(rhs->ty, tok);
    if (rhs->ty->base->kind == TY_VLA) {
      lhs = new_binary(ND_MUL, sz, lhs, tok);
      return new_binary(ND_ADD, rhs, lhs, tok);
    }
    lhs = new_binary(ND_MUL, lhs, sz, tok);
    return new_binary(ND_ADD, lhs, rhs, tok);
  }

  error_tok(tok, "invalid operands");
}

static Node *new_sub(Node *lhs, Node *rhs, Token *tok) {
  if (addsub_overload(&lhs, &rhs))
    return new_binary(ND_SUB, lhs, rhs, tok);

  if (lhs->ty->base && rhs->ty->base && is_compatible(lhs->ty->base, rhs->ty->base)) {
    Node *sz = new_cast(ptr_base_size(lhs->ty, tok), ty_ptrdiff_t);
    lhs = new_cast(lhs, ty_ptrdiff_t);
    rhs = new_cast(rhs, ty_ptrdiff_t);
    return new_binary(ND_DIV, new_binary(ND_SUB, lhs, rhs, tok), sz, tok);
  }

  error_tok(tok, "invalid operands");
}
