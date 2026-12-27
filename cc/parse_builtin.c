// 構文解析: 組み込み関数（__builtin_…）

#include "parse_int.h"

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

// 上から・下から続く 0 の数（2026-12-28。前はインラインアセンブリのマクロで、使う関数のレジスタが減っていた）
uint64_t const_rbit(uint64_t v, int bits) {
  uint64_t r = 0;
  for (int i = 0; i < bits; i++)
    r = r << 1 | (v >> i & 1);
  return r;
}

int const_clz(uint64_t v, int bits) {
  int n = 0;
  while (n < bits && !(v >> (bits - 1 - n) & 1))
    n++;
  return n;
}

static Node *builtin_count_zeros(Token **rest, Token *tok) {
  Token *start = tok;
  bool low = equal(tok, "__builtin_ctz") || equal(tok, "__builtin_ctzl") || equal(tok, "__builtin_ctzll");
  Type *ty = equal(tok, "__builtin_ctz") || equal(tok, "__builtin_clz") ? ty_uint : ty_ulong;
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *x = new_cast(assign(&tok, tok), ty);
  add_type(x);
  *rest = skip_tk(tok, TK_RPAREN);
  int64_t v;
  if (is_const_expr(x, &v))
    return new_num(const_clz(low ? const_rbit(v, ty->size * 8) : v, ty->size * 8), start);
  if (low) {
    x = new_unary(ND_RBIT, x, start);
    x->ty = ty;
  }
  Node *node = new_unary(ND_CLZ, x, start);
  node->ty = ty_int;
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
  {"__builtin_clz", builtin_count_zeros, false},
  {"__builtin_clzl", builtin_count_zeros, false},
  {"__builtin_clzll", builtin_count_zeros, false},
  {"__builtin_ctz", builtin_count_zeros, false},
  {"__builtin_ctzl", builtin_count_zeros, false},
  {"__builtin_ctzll", builtin_count_zeros, false},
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
Node *builtin_functions(Token **rest, Token *tok) {
  for (size_t i = 0; i < sizeof builtins / sizeof *builtins; i++) {
    const Builtin *b = &builtins[i];
    if (b->prefix ? !strncmp(tok->loc, b->name, strlen(b->name)) : equal(tok, b->name))
      return b->parse(rest, tok);
  }
  return NULL;
}
