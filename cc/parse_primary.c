// 構文解析: 一次式、_Generic、複合リテラル、組み込み関数

#include "omp_int.h"

static Node *generic_selection(Token **rest, Token *tok) {
  Token *start = tok;
  tok = skip_tk(tok, TK_LPAREN);

  Type *t1;
  if (is_typename(tok)) {
    t1 = typename(&tok, tok);
  } else {
    Node *ctrl = assign(&tok, tok);
    add_type(ctrl);
    t1 = unqual(ptr_decay(ctrl->ty));
  }
  Node *ret = NULL;
  Node *def = NULL;

  struct {
    Type **data;
    int32_t cap;
    int32_t len;
  } types = {0};

  while (comma_list(rest, &tok, TK_RPAREN, true)) {
    if (tok->kind == TK_default) {
      if (def)
        error_tok(tok, "duplicate default generic association");

      tok = skip_tk(tok->next, TK_COLON);
      def = assign(&tok, tok);
      continue;
    }

    Token *ty_tok = tok;
    Type *basety = declspec(&tok, tok, &(VarAttr){0}, SC_NONE);
    Type *t2 = declarator2(&tok, tok, basety, NULL);
    declarator3(basety, t2, true, false);

    for (int32_t i = 0; i < types.len; i++)
      if (is_compatible2(types.data[i], t2))
        error_tok(ty_tok, "'_Generic' association compatible with a previous type");

    if (types.len == types.cap)
      GrowArr(types.data, &types.cap);
    types.data[types.len++] = t2;

    Node *node = assign(&tok, skip_tk(tok, TK_COLON));
    if (is_compatible2(t1, t2)) {
      if (ret)
        internal_error();
      ret = node;
    }
  }

  free(types.data);

  if (ret)
    return ret;
  if (!def)
    error_tok(start, "controlling type not compatible with any association type");
  return def;
}

Node *compound_literal(Token **rest, Token *tok) {
  Token *start = tok;
  VarAttr attr = {0};
  Type *ty = declspec(&tok, tok, &attr, SC_CONSTEXPR | SC_REGISTER | SC_STATIC | SC_THREAD);

  ty = declarator(&tok, tok, ty, NULL);

  if (ty->kind == TY_VOID ||
      ty->kind == TY_FUNC ||
      ty->kind == TY_VLA ||
      (ty->size < 0 && ty->kind != TY_ARRAY))
    error_tok(tok, "invalid compound literal type");

  ty = qual_constexpr(ty, &attr, tok);

  Node *expr = NULL;
  chain_expr(&expr, calc_vla2(ty, tok, &attr));

  tok = skip_tk(tok, TK_RPAREN);

  if (is_const_context() || (attr.strg & SC_STATIC)) {
    Obj *var = new_anon_gvar(ty);
    var->is_compound_lit = true;
    var->alt_align = attr.align;
    if (attr.strg & SC_THREAD)
      var->kind = OBJ_TLS;

    if (attr.strg & SC_CONSTEXPR)
      constexpr_initializer(rest, tok, var, var);
    else
      gvar_initializer(rest, tok, var);

    chain_expr(&expr, new_var_node(var, start));
    return expr;
  }

  chk_local_tls(&attr, tok);

  Obj *var = new_lvar2(ty, decl_scope());
  var->is_compound_lit = true;
  var->alt_align = attr.align;

  if (attr.strg & SC_CONSTEXPR) {
    Obj *init_var = new_anon_gvar(ty);
    constexpr_initializer(&tok, tok, init_var, var);
    chain_expr(&expr, constexpr_lvar_init(init_var, var, tok));
  } else {
    chain_expr(&expr, lvar_initializer(&tok, tok, var, false));
  }
  chain_expr(&expr, new_var_node(var, start));
  *rest = tok;
  return expr;
}

Node *primary(Token **rest, Token *tok) {
  if (tok->kind == TK_Generic)
    return generic_selection(rest, tok->next);

  if (tok->kind == TK_IDENT) {
    VarScope *sc = find_var(tok);
    *rest = tok->next;

    if (sc) {
      if (sc->var)
        return omp_ref(sc->var, tok, find_var_past_base);
      if (sc->enum_val) {
        if (sc->enum_val->ty->kind == TY_BITINT) {
          Node *n = new_node(ND_NUM, tok);
          n->num.bitint_data = calloc(1, bitint_buffer_size(sc->enum_val->ty));
          n->num.bitint_data->as64 = sc->enum_val->val;
          n->ty = sc->enum_val->ty;
          return n;
        }
        Node *n = new_num(sc->enum_val->val, tok);
        n->ty = (sc->enum_val->ty->is_int_enum) ? ty_int : sc->enum_val->ty;
        return n;
      }
    }

    if (tok->next->kind == TK_LPAREN) {
      Node *node = builtin_functions(rest, tok);
      if (node)
        return node;

      if (opt_std < STD_C99)
        return new_var_node(func_prototype_implicit(tok), tok);

      const char *h = header_of(tok);
      if (h)
        error_tok_include(tok, h, "implicit declaration of function '%.*s'; did you forget '#include <%s>'?",
                          tok->len, tok->loc, h);
      NameGuess g = guess_var(tok, true);
      if (g.name)
        error_tok_replace(tok, g.name, g.len, "implicit declaration of function '%.*s'; did you mean '%.*s'?",
                          tok->len, tok->loc, g.len, g.name);
      error_tok(tok, "implicit declaration of function '%.*s'", tok->len, tok->loc);
    }
    NameGuess g = guess_var(tok, false);
    if (g.name)
      error_tok_replace(tok, g.name, g.len, "'%.*s' undeclared; did you mean '%.*s'?", tok->len, tok->loc, g.len,
                        g.name);
    error_tok(tok, "'%.*s' undeclared", tok->len, tok->loc);
  }

  if (tok->kind == TK_STR) {
    Obj *var = string_literal_var(tok);
    *rest = tok->next;
    return new_var_node(var, tok);
  }

  if (tok->kind == TK_true || tok->kind == TK_false) {
    *rest = tok->next;
    return new_boolean(tok->kind == TK_true, tok);
  }

  if (tok->kind == TK_nullptr) {
    *rest = tok->next;
    Node *node = new_node(ND_NUM, tok);
    node->ty = ty_nullptr;
    node->tok = tok;
    return node;
  }

  if (tok->kind == TK_PP_NUM || tok->kind == TK_CHAR_LIT) {
    Node *node = new_node(ND_NUM, tok);
    convert_pp_imag_ok = true;
    convert_pp_number(tok, node);
    convert_pp_imag_ok = false;
    *rest = tok->next;
    if (convert_pp_imag)
      return cx_imag_literal(node);
    return node;
  }

  if (tok->kind == TK_PP_NUM_PPEV || tok->kind == TK_CHAR_LIT_PPEV) {
    tok->kind--;
    Node *node = new_node(ND_NUM, tok);
    convert_pp_number(tok, node);
    *rest = tok->next;

    if (is_integer(node->ty))
      node->ty = node->ty->is_unsigned ? ty_uintmax_t : ty_intmax_t;
    else if (node->ty->kind == TY_BITINT)
      int_or_trunc_bitint(&node, true);
    else
      error_tok(tok, "non-integer numeric literal in preprocessor expression");
    return node;
  }

  if (tok->kind == TK_INTMAX_NUM) {
    Node *node = new_node(ND_NUM, tok);
    node->num.val = tok->ival;
    node->ty = ty_intmax_t;
    *rest = tok->next;
    return node;
  }

  if (tok->kind == TK_FUNCTION) {
    if (!fnctx) {
      if (!empty_name) {
        empty_name = new_anon_gvar(array_of(add_qual(Q_CONST, ty_pchar, tok), 1));
        empty_name->init_data = arena_strdup(&cc1_arena, "");
      }
      *rest = tok->next;
      return new_var_node(empty_name, tok);
    }
    if (!fnctx->fnname) {
      char *name = fnctx->fn->name;
      fnctx->fnname = new_static_lvar(array_of(add_qual(Q_CONST, ty_pchar, tok),
                                               strlen(name) + 1));
      fnctx->fnname->init_data = name;
    }
    *rest = tok->next;
    return new_var_node(fnctx->fnname, tok);
  }

  error_tok(tok, "expected an expression");
}
