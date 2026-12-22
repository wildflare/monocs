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

static Node *checked_arith(Token **rest, Token *tok, NodeKind kind) {
  Node *node = new_node(ND_CKD_ARITH, tok);
  node->arith_kind = kind;
  tok = skip_tk(tok->next, TK_LPAREN);
  node->m.lhs = assign(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->m.rhs = assign(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->m.target = assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  add_type(node);

  Token *bad_tok = NULL;
  if (node->m.target->ty->kind != TY_PTR ||
      node->m.target->ty->base->kind == TY_BOOL ||
      !is_int_class(node->m.target->ty->base))
    bad_tok = node->m.target->tok;
  else if (!is_int_class(node->m.lhs->ty))
    bad_tok = node->m.lhs->tok;
  else if (!is_int_class(node->m.rhs->ty))
    bad_tok = node->m.rhs->tok;
  if (bad_tok)
    error_tok(bad_tok, "operand invalid for integer overflow arithmetic");

  return node;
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

static Node *builtin_alloca(Token **rest, Token *tok) {
  Node *node = assign(&tok, skip_tk(tok->next, TK_LPAREN));
  node = new_unary(ND_ALLOCA, node, tok);
  *rest = skip_tk(tok, TK_RPAREN);

  scope->has_alloca = true;
  fnctx->dont_dealloc_vla = true;
  return node;
}

static Node *builtin_frame_address(Token **rest, Token *tok) {
  Node *node = new_node(ND_FRAME_ADDR, tok);
  node->ty = pointer_to(ty_void);
  node->num.val = const_expr(&tok, skip_tk(tok->next, TK_LPAREN));
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_return_address(Token **rest, Token *tok) {
  Node *node = new_node(ND_RTN_ADDR, tok);
  node->ty = pointer_to(ty_void);
  node->num.val = const_expr(&tok, skip_tk(tok->next, TK_LPAREN));
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_extract_return_addr(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *node = assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_atomic_chk(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *node = nonvoid_ptr(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  if (!(node->ty->base->qual & Q_ATOMIC))
    node->ty = pointer_to(add_qual(Q_ATOMIC, node->ty->base, node->tok));
  return node;
}

static Node *builtin_atomic_arith(Token **rest, Token *tok) {
  return atomic_builtin_op(rest, tok, false);
}

static Node *builtin_atomic_fetch(Token **rest, Token *tok) {
  return atomic_builtin_op(rest, tok, true);
}

static Node *builtin_atomic_thread_fence(Token **rest, Token *tok) {
  Node *node = new_node(ND_THREAD_FENCE, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

// バイトの並びの入れ替え（<endian.h> の be32toh など。2026-12-11）。定数なら定数に畳む（GCC と同じく static の
// 初期化子・case に書ける）。ほかは ND_BSWAP（rev・rev16）
static Node *builtin_bswap(Token **rest, Token *tok) {
  Token *start = tok;
  int bytes = equal(tok, "__builtin_bswap16") ? 2 : equal(tok, "__builtin_bswap32") ? 4 : 8;
  Type *ty = bytes == 2 ? ty_ushort : bytes == 4 ? ty_uint : ty_ulong;
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *x = new_cast(assign(&tok, tok), ty);
  add_type(x);
  *rest = skip_tk(tok, TK_RPAREN);
  int64_t v;
  if (is_const_expr(x, &v)) {
    uint64_t u = v, r = 0;
    for (int i = 0; i < bytes; i++)
      r = (r << 8) | ((u >> (8 * i)) & 0xff);
    Node *n = new_num((int64_t)r, start);
    n->ty = ty;
    return n;
  }
  Node *node = new_unary(ND_BSWAP, x, start);
  node->ty = ty;
  return node;
}

static Node *builtin_constant_p(Token **rest, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *exp = conditional(&tok, tok);
  add_type(exp);

  if (((is_integer(exp->ty) || is_ptr(exp->ty)) && is_const_expr(exp, NULL)) ||
      (is_flonum(exp->ty) && is_const_fp(exp, NULL)) ||
      (exp->ty->kind == TY_BITINT && is_const_bitint(exp, NULL)) ||
      (exp->kind == ND_VAR && exp->m.var->is_string_lit))
    node->num.val = 1;

  node->ty = ty_int;
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_expect(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *node = new_cast(assign(&tok, tok), ty_long);
  tok = skip_tk(tok, TK_COMMA);
  assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_expect_with_probability(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *node = new_cast(assign(&tok, tok), ty_long);
  tok = skip_tk(tok, TK_COMMA);
  assign(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_offsetof(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Type *ty = typename(&tok, tok);
  Node *node = new_unary(ND_DEREF, new_cast(new_num(0, tok), pointer_to(ty)), tok);
  tok = skip_tk(tok, TK_COMMA);
  Token dot = {.kind = TK_DOT, .loc = ".", .len = 1, .next = tok, .origin = tok};
  node = postfix(node, &tok, &dot);
  add_type(node);
  *rest = skip_tk(tok, TK_RPAREN);

  int64_t ofs;
  if (eval_non_var_ofs(node, &ofs))
    return new_size_t(ofs, tok);
  return new_cast(new_unary(ND_ADDR, node, tok), ty_size_t);
}

static Node *builtin_add_overflow(Token **rest, Token *tok) {
  return checked_arith(rest, tok, ND_ADD);
}

static Node *builtin_sub_overflow(Token **rest, Token *tok) {
  return checked_arith(rest, tok, ND_SUB);
}

static Node *builtin_mul_overflow(Token **rest, Token *tok) {
  return checked_arith(rest, tok, ND_MUL);
}

static Node *builtin_types_compatible_p(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Type *t1 = typename(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  Type *t2 = typename(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return new_num(is_compatible(t1, t2), tok);
}

static Node *builtin_unreachable(Token **rest, Token *tok) {
  Node *node = new_node(ND_UNREACHABLE, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_c23_va_start(Token **rest, Token *tok) {
  Node *node = new_node(ND_VA_START, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->m.lhs = conditional(&tok, tok);
  if (tok->kind == TK_COMMA)
    assign(&tok, tok->next);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_va_start(Token **rest, Token *tok) {
  Node *node = new_node(ND_VA_START, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->m.lhs = conditional(&tok, tok);
  assign(&tok, skip_tk(tok, TK_COMMA));
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_va_copy(Token **rest, Token *tok) {
  Node *node = new_node(ND_VA_COPY, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->m.lhs = conditional(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->m.rhs = conditional(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_va_end(Token **rest, Token *tok) {
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *node = conditional(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_va_arg(Token **rest, Token *tok) {
  Node *node = new_node(ND_VA_ARG, tok);
  tok = skip_tk(tok->next, TK_LPAREN);

  Node *ap_arg = conditional(&tok, tok);
  add_type(ap_arg);
  node->m.lhs = ap_arg;
  tok = skip_tk(tok, TK_COMMA);

  VarAttr attr = {0};
  Type *ty = typename2(&tok, tok, &attr);
  *rest = skip_tk(tok, TK_RPAREN);

  if (va_arg_need_copy(ty))
    node->m.var = new_lvar(ty);

  node->ty = pointer_to(ty);
  node = new_unary(ND_DEREF, node, tok);

  Node *calc = calc_vla2(ty, tok, &attr);
  if (calc)
    return new_binary(ND_COMMA, calc, node, tok);
  return node;
}

static Node *builtin_compare_and_swap(Token **rest, Token *tok) {
  Node *node = new_node(ND_CAS, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->cas.addr = nonvoid_ptr(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->cas.old_val = nonvoid_ptr(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->cas.new_val = assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_atomic_exchange(Token **rest, Token *tok) {
  Node *node = new_node(ND_EXCH, tok);
  tok = skip_tk(tok->next, TK_LPAREN);
  node->m.lhs = nonvoid_ptr(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  node->m.rhs = assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

static Node *builtin_math_constant(Token **rest, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  const char *loc = tok->loc + 24;
  int len = tok->len - 24;

  if (equal_substr(loc, len, "nanf")) {
    node->num.constant = MATH_CONSTANT_NANF;
    node->ty = ty_float;
  } else if (equal_substr(loc, len, "inff")) {
    node->num.constant = MATH_CONSTANT_INFF;
    node->ty = ty_float;
  } else if (equal_substr(loc, len, "nansf")) {
    node->num.constant = MATH_CONSTANT_NANSF;
    node->ty = ty_float;
  } else if (equal_substr(loc, len, "nans")) {
    node->num.constant = MATH_CONSTANT_NANS;
    node->ty = ty_double;
  } else if (equal_substr(loc, len, "nansl")) {
    node->num.constant = MATH_CONSTANT_NANSL;
    node->ty = ty_ldouble;
  } else {
    error_tok(tok, "unknown math constant");
  }
  tok = skip_tk(tok->next, TK_LPAREN);
  *rest = skip_tk(tok, TK_RPAREN);
  return node;
}

// 組み込み関数の名前と、読む関数（prefix なら、名前の頭が合えばよい）
typedef struct {
  const char *name;
  Node *(*parse)(Token **rest, Token *tok);
  bool prefix;
} Builtin;

static const Builtin builtins[] = {
  {"__builtin_complex", cx_builtin_complex, false},
  {"__builtin_alloca", builtin_alloca, false},
  {"__builtin_frame_address", builtin_frame_address, false},
  {"__builtin_return_address", builtin_return_address, false},
  {"__builtin_extract_return_addr", builtin_extract_return_addr, false},
  {"__builtin_atomic_chk", builtin_atomic_chk, false},
  {"__builtin_atomic_arith_", builtin_atomic_arith, true},
  {"__builtin_atomic_fetch_", builtin_atomic_fetch, true},
  {"__builtin_atomic_thread_fence", builtin_atomic_thread_fence, false},
  {"__builtin_bswap16", builtin_bswap, false},
  {"__builtin_bswap32", builtin_bswap, false},
  {"__builtin_bswap64", builtin_bswap, false},
  {"__builtin_constant_p", builtin_constant_p, false},
  {"__builtin_expect", builtin_expect, false},
  {"__builtin_expect_with_probability", builtin_expect_with_probability, false},
  {"__builtin_offsetof", builtin_offsetof, false},
  {"__builtin_add_overflow", builtin_add_overflow, false},
  {"__builtin_sub_overflow", builtin_sub_overflow, false},
  {"__builtin_mul_overflow", builtin_mul_overflow, false},
  {"__builtin_types_compatible_p", builtin_types_compatible_p, false},
  {"__builtin_unreachable", builtin_unreachable, false},
  {"__builtin_c23_va_start", builtin_c23_va_start, false},
  {"__builtin_va_start", builtin_va_start, false},
  {"__builtin_va_copy", builtin_va_copy, false},
  {"__builtin_va_end", builtin_va_end, false},
  {"__builtin_va_arg", builtin_va_arg, false},
  {"__builtin_compare_and_swap", builtin_compare_and_swap, false},
  {"__builtin_atomic_exchange", builtin_atomic_exchange, false},
  {"__builtin_math_constant_", builtin_math_constant, true},
};

// tok が組み込み関数の名前なら、呼び出しを読む。違えば NULL
static Node *builtin_functions(Token **rest, Token *tok) {
  for (size_t i = 0; i < sizeof builtins / sizeof *builtins; i++) {
    const Builtin *b = &builtins[i];
    if (b->prefix ? !strncmp(tok->loc, b->name, strlen(b->name)) : equal(tok, b->name))
      return b->parse(rest, tok);
  }
  return NULL;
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
        error_tok(tok, "implicit declaration of function '%.*s'; did you forget '#include <%s>'?",
                  tok->len, tok->loc, h);
      NameGuess g = guess_var(tok, true);
      if (g.name)
        error_tok(tok, "implicit declaration of function '%.*s'; did you mean '%.*s'?", tok->len,
                  tok->loc, g.len, g.name);
      error_tok(tok, "implicit declaration of function '%.*s'", tok->len, tok->loc);
    }
    NameGuess g = guess_var(tok, false);
    if (g.name)
      error_tok(tok, "'%.*s' undeclared; did you mean '%.*s'?", tok->len, tok->loc, g.len, g.name);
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
