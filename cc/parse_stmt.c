// 構文解析: 文

#include "omp_int.h"

static Node *expr_stmt(Token **rest, Token *tok);

bool is_typename_paren2(Token **rest, Token *tok, Type **ty, VarAttr *attr) {
  if (skip_paren(tok->next)->kind != TK_LCURLY) {
    *ty = typename2(&tok, tok, attr);
    *rest = skip_tk(tok, TK_RPAREN);
    return true;
  }
  return false;
}

void eval_static_assert(Token **rest, Token *tok) {
  Node *node = conditional(&tok, skip_tk(tok, TK_LPAREN));
  add_type(node);

  bool res;
  if (is_integer(node->ty)) {
    res = eval(node);
  } else if (node->ty->kind == TY_BITINT) {
    BitBuf *val = eval_bitint(node);
    res = eval_bitint_to_bool(node->ty->bit_cnt, val);
    free(val);
  } else {
    error_tok(tok, "static_assert argument not integer");
  }
  if (!res)
    error_tok(tok, "static assertion failed");

  if (tok->kind == TK_COMMA) {
    if (tok->next->kind != TK_STR)
      error_tok(tok, "expected string literal");
    tok = tok->next->next;
  }
  *rest = skip_tk(tok, TK_RPAREN);
}

static void case_range(Token **rest, Token *tok, Node *sw, Node *case_node) {
  int64_t lo = const_expr(&tok, tok);
  int64_t hi;
  if (consume_tk(&tok, tok, TK_DOT3))
    hi = const_expr(&tok, tok);
  else
    hi = lo;

  Type *ty = sw->ctrl.cond->ty;
  if (ty->size <= 4) {
    if (!ty->is_unsigned)
      lo = (int32_t)lo, hi = (int32_t)hi;
    else
      lo = (uint32_t)lo, hi = (uint32_t)hi;
  }
  if (hi != lo && less_eq(ty, hi, lo))
    error_tok(tok, "empty case range specified");

  for (CaseRange *cr = sw->ctrl.sw_cases; cr; cr = cr->next)
    if ((less_eq(ty, cr->lo, lo) && less_eq(ty, lo, cr->hi)) ||
        (less_eq(ty, lo, cr->lo) && less_eq(ty, cr->lo, hi)))
      error_tok(tok, "duplicated case");

  *rest = skip_tk(tok, TK_COLON);

  // Merge adjacent ranges
  if (opt_optimize) {
    CaseRange *lo_adj = NULL;
    CaseRange *hi_adj = NULL;
    for (CaseRange *cr = sw->ctrl.sw_cases; cr; cr = cr->next) {
      if (cr->label != case_node)
        break;
      if (less_eq(ty, cr->hi, lo) && (uint64_t)cr->hi + 1 == lo)
        lo_adj = cr;
      else if (less_eq(ty, hi, cr->lo) && (uint64_t)hi + 1 == cr->lo)
        hi_adj = cr;
    }

    if (lo_adj && hi_adj) {
      if (lo_adj->next)
        hi_adj->lo = lo_adj->lo, *lo_adj = *lo_adj->next;
      else
        lo_adj->hi = hi_adj->hi, *hi_adj = *hi_adj->next;
      return;
    }
    if (lo_adj) {
      lo_adj->hi = hi;
      return;
    }
    if (hi_adj) {
      hi_adj->lo = lo;
      return;
    }
  }

  CaseRange *cr = arena_malloc(&ast_arena, sizeof(CaseRange));
  cr->label = case_node;
  cr->lo = lo;
  cr->hi = hi;
  cr->next = sw->ctrl.sw_cases;
  sw->ctrl.sw_cases = cr;
}

static Token *label_stmt(Token **rest, Token *tok, Node **stmt) {
  Node *case_node = NULL;

  Token head = {0};
  Token *cur = &head;

  for (;;) {
    if (tok->kind == TK_IDENT && tok->next->kind == TK_COLON) {
      Token *start = tok;
      cur = cur->label_next = tok;
      tok = tok->next->next;

      LocalLabel *ll = NULL;
      for (Scope *sc = scope; sc; sc = sc->parent)
        if ((ll = find_local_label(sc, start)))
          break;

      if (ll) {
        if (ll->label)
          error_tok(start, "duplicated label");
        (*stmt) = (*stmt)->next = ll->label = new_label(ND_LABEL, start);
        continue;
      }

      if (!fnctx->defr_ctx) {
        Node *node = new_label(ND_LABEL, start);
        node->lbl.next = fnctx->labels;
        (*stmt) = (*stmt)->next = fnctx->labels = node;
      }
      continue;
    }

    if (tok->kind == TK_case || tok->kind == TK_default) {
      if (!case_node) {
        (*stmt) = (*stmt)->next = case_node = new_label(ND_CASE, tok);

        JumpContext *ctx = jump_ctx;
        for (; ctx; ctx = ctx->next)
          if (ctx->node->kind == ND_SWITCH)
            break;
        if (!ctx)
          error_tok(tok, "stray case");
        if (jump_ctx->dfr_lvl != fnctx->defr || jump_ctx->dfr_ctx != fnctx->defr_ctx)
          error_tok(tok, "illegal jump");
        case_node->cases.parent_sw = ctx->node;
      }

      if (tok->kind == TK_default) {
        if (case_node->cases.parent_sw->ctrl.sw_default)
          error_tok(tok, "duplicated default");
        case_node->cases.parent_sw->ctrl.sw_default = case_node;

        case_node->kind = ND_DEFAULT;
        tok = skip_tk(tok->next, TK_COLON);
        continue;
      }

      case_range(&tok, tok->next, case_node->cases.parent_sw, case_node);
      continue;
    }
    break;
  }

  *rest = tok;

  cur->label_next = NULL;
  return head.label_next;
}

static Node *secondary_block(Token **rest, Token *tok) {
  if (tok->kind == TK_LCURLY)
    return compound_stmt(rest, tok->next, ND_BLOCK);

  DeferStmt *dfr = enter_stmt_scope();

  Node head = {0};
  Node *cur = &head;

  Token *label_list = label_stmt(&tok, tok, &cur);
  cur->next = stmt(rest, tok, label_list);

  return leave_stmt_scope(dfr, head.next);
}

static void loop_body(Token **rest, Token *tok, Node *node, Token *label_list) {
  JumpContext ctx = {.next = jump_ctx};
  jump_ctx = &ctx;

  ctx.labels = label_list;
  ctx.node = node;
  ctx.dfr_lvl = fnctx->defr;
  ctx.dfr_ctx = fnctx->defr_ctx;

  node->ctrl.then = secondary_block(rest, tok);

  jump_ctx = ctx.next;
}

static JumpContext *resolve_labeled_jump(Token **rest, Token *tok) {
  bool is_cont = tok->kind == TK_continue;

  Token *name = NULL;
  if (tok->next->kind == TK_IDENT)
    name = tok = tok->next;
  *rest = skip_tk(tok->next, TK_SEMI);

  for (JumpContext *ctx = jump_ctx; ctx; ctx = ctx->next) {
    if (is_cont && ctx->node->kind == ND_SWITCH)
      continue;
    if (!name)
      return ctx;
    for (Token *t = ctx->labels; t; t = t->label_next)
      if (equal_tok(t, name))
        return ctx;
  }
  error_tok(tok, "cannot resolve jump");
}

static Node *return_stmt(Token **rest, Token *tok) {
  if (fnctx->defr_ctx)
    error_tok(tok, "return in defer block");

  Node *node = new_node(ND_RETURN, tok);
  node->dfr_from = fnctx->defr;
  if (consume_tk(rest, tok->next, TK_SEMI))
    return node;

  Node *n = expression(&tok, tok->next);
  add_type(n);

  if (fnctx->fn->ty->return_ty->kind != TY_VOID)
    n = assign_cast(fnctx->fn->ty->return_ty, n);

  node->m.lhs = n;
  *rest = skip_tk(tok, TK_SEMI);
  return node;
}

static Node *if_stmt(Token **rest, Token *tok) {
  DeferStmt *dfr = enter_stmt_scope();

  Node *node = new_node(ND_IF, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->ctrl.cond = cond_cast(cond_declaration(&tok, tok, TK_RPAREN, 0));
  node->ctrl.then = secondary_block(&tok, tok);
  if (tok->kind == TK_else)
    node->ctrl.els = secondary_block(&tok, tok->next);

  *rest = tok;
  return leave_stmt_scope(dfr, node);
}

static Node *switch_stmt(Token **rest, Token *tok, Token *label_list) {
  DeferStmt *dfr = enter_stmt_scope();

  Node *node = new_node(ND_SWITCH, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->ctrl.cond = cond_declaration(&tok, tok, TK_RPAREN, 0);

  if (!int_or_trunc_bitint(&node->ctrl.cond, true))
    error_tok(tok, "controlling expression not integer");

  JumpContext ctx = {.next = jump_ctx, .node = node};
  jump_ctx = &ctx;

  ctx.labels = label_list;
  ctx.dfr_lvl = fnctx->defr;
  ctx.dfr_ctx = fnctx->defr_ctx;

  node->ctrl.then = secondary_block(rest, tok);

  jump_ctx = ctx.next;
  return leave_stmt_scope(dfr, node);
}

static Node *for_stmt(Token **rest, Token *tok, Token *label_list) {
  DeferStmt *dfr = enter_stmt_scope();

  Node *node = new_node(ND_FOR, tok);
  tok = skip_tk(tok->next, TK_LPAREN);

  if (is_typename(tok)) {
    Node *expr = declaration(&tok, tok);
    if (expr)
      node->ctrl.for_init = new_unary(ND_EXPR_STMT, expr, tok);
  } else {
    node->ctrl.for_init = expr_stmt(&tok, tok);
  }

  if (!consume_tk(&tok, tok, TK_SEMI)) {
    node->dfr_dest = fnctx->defr;
    node->ctrl.cond = cond_cast(cond_declaration(&tok, tok, TK_SEMI, 1));
    node->dfr_from = fnctx->defr;
  }

  if (tok->kind != TK_RPAREN)
    node->ctrl.for_inc = expression(&tok, tok);
  tok = skip_tk(tok, TK_RPAREN);

  loop_body(rest, tok, node, label_list);

  return leave_stmt_scope(dfr, node);
}

static Node *while_stmt(Token **rest, Token *tok, Token *label_list) {
  DeferStmt *dfr = enter_stmt_scope();

  Node *node = new_node(ND_FOR, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->dfr_dest = fnctx->defr;
  node->ctrl.cond = cond_cast(cond_declaration(&tok, tok, TK_RPAREN, 1));
  node->dfr_from = fnctx->defr;

  loop_body(rest, tok, node, label_list);

  return leave_stmt_scope(dfr, node);
}

static Node *do_stmt(Token **rest, Token *tok, Token *label_list) {
  DeferStmt *dfr = enter_stmt_scope();

  Node *node = new_node(ND_DO, tok);

  loop_body(&tok, tok->next, node, label_list);

  tok = skip_tk(tok, TK_while);
  tok = skip_tk(tok, TK_LPAREN);
  node->ctrl.cond = cond_cast(expression(&tok, tok));
  tok = skip_tk(tok, TK_RPAREN);
  *rest = skip_tk(tok, TK_SEMI);
  return leave_stmt_scope(dfr, node);
}

static Node *asm_statement(Token **rest, Token *tok) {
  Node *node = asm_stmt(&tok, tok);

  enter_tmp_scope();
  prepare_inline_asm(node);
  leave_scope();

  *rest = skip_tk(tok, TK_SEMI);
  return node;
}

static Node *goto_stmt(Token **rest, Token *tok) {
  if (tok->next->kind == TK_MUL) {
    // [GNU] `goto *ptr` jumps to the address specified by `ptr`.
    Node *node = new_node(ND_GOTO_EXPR, tok);
    Node *expr = expression(&tok, tok->next->next);
    add_type(expr);
    if (expr->ty->kind != TY_PTR)
      error_tok(node->tok, "expected pointer");
    node->m.lhs = expr;
    *rest = skip_tk(tok, TK_SEMI);
    return node;
  }
  Node *node = new_node(ND_GOTO, ident_tok(&tok, tok->next));
  push_goto(node);

  *rest = skip_tk(tok, TK_SEMI);
  return node;
}

static Node *jump_stmt(Token **rest, Token *tok) {
  JumpContext *ctx = resolve_labeled_jump(rest, tok);
  if (ctx->dfr_ctx != fnctx->defr_ctx)
    error_tok(tok, "illegal jump");

  Node *node = new_node(tok->kind == TK_continue ? ND_CONT : ND_BREAK, tok);
  node->jmp.parent_loop = ctx->node;
  node->dfr_dest = ctx->dfr_lvl;
  node->dfr_from = fnctx->defr;
  return node;
}

static Node *defer_stmt(Token **rest, Token *tok) {
  Token *prev = fnctx->defr_ctx;
  fnctx->defr_ctx = tok;
  Node *node = secondary_block(rest, tok->next);
  add_type(node);
  fnctx->defr_ctx = prev;
  new_defr(DF_DEFER_STMT)->stmt = node;
  return new_node(ND_NULL_STMT, tok);
}

Node *stmt(Token **rest, Token *tok, Token *label_list) {
  switch (tok->kind) {
  case TK_return:   return return_stmt(rest, tok);
  case TK_if:       return if_stmt(rest, tok);
  case TK_switch:   return switch_stmt(rest, tok, label_list);
  case TK_for:      return for_stmt(rest, tok, label_list);
  case TK_while:    return while_stmt(rest, tok, label_list);
  case TK_do:       return do_stmt(rest, tok, label_list);
  case TK_asm:      return asm_statement(rest, tok);
  case TK_goto:     return goto_stmt(rest, tok);
  case TK_break:    return jump_stmt(rest, tok);
  case TK_continue: return jump_stmt(rest, tok);
  case TK_defer:    return defer_stmt(rest, tok);
  case TK_LCURLY:   return compound_stmt(rest, tok->next, ND_BLOCK);
  default:          return expr_stmt(rest, tok);
  }
}

Node *compound_stmt2(Token **rest, Token *tok, NodeKind kind) {
  Node *node = new_node(kind, tok);
  node->dfr_dest = fnctx->defr;

  while (consume_tk(&tok, tok, TK_GNU_label)) {
    bool first = true;
    for (; comma_list(&tok, &tok, TK_SEMI, !first); first = false) {
      LocalLabel *ll = arena_calloc(&ast_arena, sizeof(LocalLabel));
      ll->name = ident_tok(&tok, tok);
      ll->next = scope->labels;
      scope->labels = ll;
    }
  }

  Node head = {0};
  Node *cur = &head;
  Node *result = NULL;
  for (;;) {
    Token *label_list = label_stmt(&tok, tok, &cur);
    if (tok->kind == TK_EOF)
      error_expected(tok, "'}'", "}");   // 閉じないまま終わった（2026-12-03）

    if (tok->kind == TK_RCURLY)
      break;
    if (consume_tk(&tok, tok, TK_SEMI))
      continue;
    if (tok->kind == TK_PRAGMA) {
      if (equal(tok, "omp")) {      // OpenMP（cc/omp.inc）
        Node *n = omp_directive(&tok, tok);
        if (n)
          cur = cur->next = n;
        continue;
      }
      pragma_pack(&tok, tok);
      continue;
    }

    Node *node;
    if (is_typename(tok)) {
      Node *expr = declaration(&tok, tok);
      if (!expr)
        continue;
      node = new_unary(ND_EXPR_STMT, expr, tok);
    } else {
      node = result = stmt(&tok, tok, label_list);
    }
    cur = cur->next = node;
  }

  if (cur->kind == ND_RETURN || cur->kind == ND_GOTO)
    fnctx->defr = node->dfr_dest;

  node->dfr_from = fnctx->defr;
  fnctx->defr = node->dfr_dest;
  node->blk.local_labels = resolve_local_gotos();
  node->no_label = leave_scope();

  if (kind == ND_STMT_EXPR && result == cur && result->kind == ND_EXPR_STMT) {
    node->blk.result = result;
    add_type(result);
    Type *ty = result->m.lhs->ty;
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
      Obj *var = new_lvar(ty);
      Node *n = new_binary(ND_ASSIGN, new_var_node(var, tok), result->m.lhs, tok);
      result->m.lhs = new_binary(ND_COMMA, n, new_var_node(var, tok), tok);
    }
  }

  node->blk.body = head.next;
  *rest = tok->next;
  return node;
}

static Node *expr_stmt(Token **rest, Token *tok) {
  if (consume_tk(rest, tok, TK_SEMI))
    return new_node(ND_NULL_STMT, tok);

  Node *n = expression(&tok, tok);
  add_type(n);
  if (n->ty->size < 0 && n->ty->kind != TY_ARRAY)
    error_tok(n->tok, "expression has incomplete type");

  Node *node = new_node(ND_EXPR_STMT, tok);
  node->m.lhs = n;
  *rest = skip_tk(tok, TK_SEMI);
  return node;
}

Node *expression(Token **rest, Token *tok) {
  Node *node = assign(&tok, tok);

  if (tok->kind == TK_COMMA) {
    node = new_binary(ND_COMMA, node, expression(&tok, tok->next), tok);
    node->is_nonlval = true;
  }
  *rest = tok;
  return node;
}
