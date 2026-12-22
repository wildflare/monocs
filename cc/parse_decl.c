// 構文解析: 局所の宣言、可変長配列

#include "parse_int.h"

Node *vla_size(Type *ty, Token *tok) {
  Node *base_sz;
  if (ty->base->kind == TY_VLA)
    base_sz = vla_size(ty->base, tok);
  else
    base_sz = new_size_t(ty->base->size, tok);

  return new_binary(ND_MUL, vla_count(ty, tok), base_sz, tok);
}

Node *calc_vla(Type *ty, Token *tok) {
  Node *n = NULL;
  do {
    if (ty->kind == TY_VLA && ty->vla_len_expr && !ty->vla_len_val) {
      if (is_const_context()) {
        chain_expr(&n, new_unknown(ty_size_t, ty->vla_len_expr->tok));
        continue;
      }
      ty->vla_len_val = new_lvar2(ty_size_t, base_scope());
      chain_expr(&n, new_binary(ND_ASSIGN, new_var_node(ty->vla_len_val, tok),
                                ty->vla_len_expr, tok));
    }
  } while (vmty_iter(&ty));
  return n;
}

static Node *declaration2(Token **rest, Token *tok, Type *basety, VarAttr *attr,
                          Obj **cond_var) {
  Token *name = NULL;
  Type *ty = declarator(&tok, tok, basety, &name);

  if (ty->kind == TY_FUNC) {
    if (attr->strg & SC_STATIC)
      error_tok(tok, "static function not in file scope");
    Obj *fn = func_prototype(tok, name, ty, attr, false);
    assembler_name(&tok, tok, fn);
    *rest = tok;
    return NULL;
  }

  chk_vardecl(ty, name, tok);
  chk_inline(attr, tok);
  ty = mode_attr(name, tok, attr, ty);
  ty = qual_constexpr(ty, attr, tok);

  Node *expr = calc_vla(ty, tok);

  if (attr->strg & SC_STATIC) {
    if (ty->kind == TY_VLA)
      error_tok(tok, "variable length arrays cannot be 'static'");

    Obj *var = new_static_lvar(ty);
    push_var_name(name, var);

    if (attr->strg & SC_THREAD)
      var->kind = OBJ_TLS;
    assembler_name(&tok, tok, var);
    aligned_attr(name, tok, attr, &var->alt_align);
    symbol_attr(name, tok, attr, var);

    if (attr->strg & SC_CONSTEXPR) {
      constexpr_initializer(&tok, skip_tk(tok, TK_EQ), var, var);
      *cond_var = var;
    } else if (tok->kind == TK_EQ) {
      gvar_initializer(&tok, tok->next, var);
      *cond_var = var;
    } else {
      chk_incomplete(var->ty, name);
    }
    *rest = tok;
    return expr;
  }

  chk_local_tls(attr, tok);

  if (ty->kind == TY_VLA) {
    fnctx->use_vla = true;

    Obj *var = alloc_ast_var(ty);
    var->vptr = new_lvar2(ty_ptrdiff_t, decl_scope());
    var->kind = OBJ_INDIR;
    push_var_name(name, var);

    Node *node = vla_size(ty, name);
    node = new_unary(ND_ALLOCA, node, name);
    node->m.var = var;

    new_defr(DF_VLA_DEALLOC)->vla = var->vptr;

    aligned_attr(name, tok, attr, &var->alt_align);
    cleanup_attr(name, tok, attr, var);

    if (tok->kind == TK_EQ) {
      tok = skip_tk(tok->next, TK_LCURLY);
      tok = skip_tk(tok, TK_RCURLY);
      node->kind = ND_ALLOCA_ZINIT;
      *cond_var = var;
    }
    *rest = tok;
    chain_expr(&expr, node);
    return expr;
  }

  Obj *var = new_lvar2(ty, decl_scope());
  push_var_name(name, var);
  assembler_name(&tok, tok, var);
  aligned_attr(name, tok, attr, &var->alt_align);
  cleanup_attr(name, tok, attr, var);

  if (attr->strg & SC_CONSTEXPR) {
    Obj *init_var = new_static_lvar(ty);
    constexpr_initializer(&tok, skip_tk(tok, TK_EQ), init_var, var);
    chain_expr(&expr, constexpr_lvar_init(init_var, var, tok));
    *cond_var = var;
  } else if (tok->kind == TK_EQ) {
    chain_expr(&expr, lvar_initializer(&tok, tok->next, var, true));
    *cond_var = var;
  } else {
    chk_incomplete(var->ty, name);
  }

  *rest = tok;
  return expr;
}

Node *cond_declaration(Token **rest, Token *tok, TokenKind stopper, int clause) {
  Node *n = NULL;

  for (;; clause++) {
    if (!is_typename(tok)) {
      chain_expr(&n, expression(&tok, tok));
      *rest = skip_tk(tok, stopper);
      return n;
    }

    VarAttr attr = {0};
    StorageClass msk = (clause == 0) ? SC_ALL : (SC_AUTO | SC_CONSTEXPR | SC_REGISTER);
    Type *basety = declspec(&tok, tok, &attr, msk);

    if (attr.strg & SC_EXTERN) {
      global_declaration(&tok, tok, basety, &attr);
      continue;
    }

    chain_expr(&n, calc_vla2(basety, tok, &attr));

    if (attr.strg & SC_TYPEDEF) {
      chain_expr(&n, parse_typedef(&tok, tok, basety, &attr));
      continue;
    }

    Obj *var = NULL;
    chain_expr(&n, declaration2(&tok, tok, basety, &attr, &var));

    while (consume_tk(&tok, tok, TK_COMMA)) {
      chain_expr(&n, declaration2(&tok, tok, basety, &attr, &var));
      var = NULL;
    }

    if (clause == 0 && consume_tk(&tok, tok, TK_SEMI))
      continue;

    if (!var)
      error_tok(tok, "invalid condition");

    chain_expr(&n, new_var_node(var, tok));
    *rest = skip_tk(tok, stopper);
    return n;
  }
}

Node *declaration(Token **rest, Token *tok) {
  VarAttr attr = {0};
  Type *basety = declspec(&tok, tok, &attr, SC_ALL | SC_INLINE);

  if (attr.strg & SC_EXTERN) {
    global_declaration(rest, tok, basety, &attr);
    return NULL;
  }

  Node *expr = calc_vla2(basety, tok, &attr);

  if (tok->kind == TK_SEMI) {
    chk_inline(&attr, tok);
    *rest = tok->next;
    return expr;
  }

  if (attr.strg & SC_TYPEDEF) {
    chk_inline(&attr, tok);
    chain_expr(&expr, parse_typedef(rest, tok, basety, &attr));
    return expr;
  }

  do {
    chain_expr(&expr, declaration2(&tok, tok, basety, &attr, &(Obj *){0}));
  } while (comma_list(rest, &tok, TK_SEMI, true));

  return expr;
}
