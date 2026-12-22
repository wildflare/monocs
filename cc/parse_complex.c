// _Complex（2026-12-11）
//
// float・double・long double の _Complex を、中では「同じ型の 2 つのメンバー（実部・虚部）の
// 構造体」（type.c の complex_type）として持ち、演算は型を決めるとき（add_type → cx_lower）に
// 実部・虚部の式に書き換える。コード生成（中間表現・今までのもの）は複素数を知らない。
// AAPCS64 の HFA と同じ形なので、引数・戻り値・可変長引数は GCC と同じになる。
//
// 書き換えた式の節は、実部・虚部の式（CxVal）を覚える。外側の演算はその式を直接使い、
// 内側の結果の一時変数は使わない（cx_take）。コード生成には
//   ({ 前に動かす式; r.re = 実部; r.im = 虚部; r; })
// の形を渡す。関数の外（大域変数の初期化子）では一時変数を作れないので、式だけを覚え、
// 定数の計算（cx_write_const）が使う。
//
// 掛け算・割り算は GCC と同じく、両方が複素数なら __mulXc3・__divXc3（Annex G の inf・NaN の
// 扱い。cc/rt/complex.c）を呼び、片方が実数なら成分ごとに計算する（実数 ÷ 複素数は呼ぶ）。
// 整数の複素数（_Complex int）と _Imaginary はない。

#include "parse_int.h"

// _Complex（2026-12-11。parse.c の終わりで取り込む）
//
// float・double・long double の _Complex を、中では「同じ型の 2 つのメンバー（実部・虚部）の
// 構造体」（type.c の complex_type）として持ち、演算は型を決めるとき（add_type → cx_lower）に
// 実部・虚部の式に書き換える。コード生成（中間表現・今までのもの）は複素数を知らない。
// AAPCS64 の HFA と同じ形なので、引数・戻り値・可変長引数は GCC と同じになる。
//
// 書き換えた式の節は、実部・虚部の式（CxVal）を覚える。外側の演算はその式を直接使い、
// 内側の結果の一時変数は使わない（cx_take）。コード生成には
//   ({ 前に動かす式; r.re = 実部; r.im = 虚部; r; })
// の形を渡す。関数の外（大域変数の初期化子）では一時変数を作れないので、式だけを覚え、
// 定数の計算（cx_write_const）が使う。
//
// 掛け算・割り算は GCC と同じく、両方が複素数なら __mulXc3・__divXc3（Annex G の inf・NaN の
// 扱い。cc/rt/complex.c）を呼び、片方が実数なら成分ごとに計算する（実数 ÷ 複素数は呼ぶ）。
// 整数の複素数（_Complex int）と _Imaginary はない。
struct CxVal {
  Node *pre;       // 実部・虚部より先に動かす式（一時変数への代入。なければ NULL）
  Node *re;
  Node *im;        // NULL なら実数（cx_parts が実数の式に返す）
  Obj *res;        // コード生成の形の結果の一時変数（外側が使ったら捨てる）
  NodeKind op;     // ND_MUL・ND_DIV を関数で計算したとき（定数の計算が a・b から計算し直す）
  CxVal *a, *b;
};

static Type *cx_elem(Type *ty) {
  return ty->members->ty;
}

static Node *cx_member(Node *e, int idx, Token *tok) {
  add_type(e);
  Member *m = unqual(e->ty)->members;
  if (idx)
    m = m->next;
  Node *n = new_unary(ND_MEMBER, e, tok);
  n->m.member = m;
  add_type(n);
  return n;
}

static Node *cx_zero(Type *ty, Token *tok) {
  Node *n = new_node(ND_NUM, tok);
  n->ty = ty;
  if (is_flonum(ty))
    n->num.fval = 0;
  return n;
}

static Node *cx_seq(Node *pre, Node *e) {
  if (!pre)
    return e;
  Node *n = new_binary(ND_COMMA, pre, e, e->tok);
  add_type(n);
  return n;
}

static Node *cx_join(Node *a, Node *b) {
  if (!a)
    return b;
  if (!b)
    return a;
  Node *n = new_binary(ND_COMMA, a, b, b->tok);
  add_type(n);
  return n;
}

// 使わなくなった結果の一時変数を、今のスコープの局所変数の並びから外す（フレームを無駄にしない）
static void cx_drop_res(Obj *var) {
  if (!var)
    return;
  for (Scope *sc = scope; sc; sc = sc->parent) {
    for (Obj **p = &sc->locals; *p; p = &(*p)->next) {
      if (*p == var) {
        *p = var->next;
        return;
      }
    }
  }
}

// 式の実部・虚部。複素数でなければ re だけ（im は NULL）
static CxVal cx_parts(Node *e) {
  add_type(e);
  if (e->cx) {
    CxVal v = *e->cx;
    cx_drop_res(v.res);
    e->cx->res = NULL;
    v.res = NULL;
    return v;
  }
  if (!cx_involved(e->ty))
    return (CxVal){.re = e};

  Token *tok = e->tok;
  if (e->kind == ND_VAR)
    return (CxVal){.re = cx_member(new_var_node(e->m.var, tok), 0, tok),
                   .im = cx_member(new_var_node(e->m.var, tok), 1, tok)};
  if (!fnctx)
    error_tok(tok, "initializer element is not a constant expression");

  Obj *t = new_lvar(unqual(e->ty));
  Node *pre = new_binary(ND_ASSIGN, new_var_node(t, tok), e, tok);
  add_type(pre);
  return (CxVal){.pre = pre,
                 .re = cx_member(new_var_node(t, tok), 0, tok),
                 .im = cx_member(new_var_node(t, tok), 1, tok)};
}

static CxVal *cx_save(CxVal v) {
  CxVal *p = arena_malloc(&ast_arena, sizeof(CxVal));
  *p = v;
  return p;
}

// 節を、v の値を持つ複素数（ty）の式にする
static void cx_make(Node *node, Type *ty, CxVal v) {
  Token *tok = node->tok;
  Node *next = node->next;
  memset(node, 0, sizeof(*node));
  node->kind = ND_STMT_EXPR;
  node->tok = tok;
  node->next = next;
  node->ty = ty;
  node->is_nonlval = true;

  Type *e = cx_elem(ty);
  v.re = new_cast(v.re, e);
  v.im = v.im ? new_cast(v.im, e) : cx_zero(e, tok);

  if (fnctx) {
    Obj *r = new_lvar(ty);
    Node head = {0};
    Node *cur = &head;
    if (v.pre)
      cur = cur->next = new_unary(ND_EXPR_STMT, v.pre, tok);
    cur = cur->next = new_unary(ND_EXPR_STMT,
                                new_binary(ND_ASSIGN, cx_member(new_var_node(r, tok), 0, tok),
                                           v.re, tok), tok);
    cur = cur->next = new_unary(ND_EXPR_STMT,
                                new_binary(ND_ASSIGN, cx_member(new_var_node(r, tok), 1, tok),
                                           v.im, tok), tok);
    cur = cur->next = new_unary(ND_EXPR_STMT, new_var_node(r, tok), tok);
    for (Node *n = head.next; n; n = n->next)
      add_type(n);
    node->blk.body = head.next;
    node->blk.result = cur;
    v.res = r;
  }
  node->cx = cx_save(v);
}

static Node *cx_new(Type *ty, CxVal v, Token *tok) {
  Node *n = new_node(ND_NUM, tok);
  cx_make(n, ty, v);
  return n;
}

// 2 回使う実数の式: 関数の中では、定数・変数でなければ一時変数に入れる
static Node *cx_once(Node **pre, Node *x, Type *ty) {
  x = new_cast(x, ty);
  if (!fnctx || x->kind == ND_NUM || x->kind == ND_VAR)
    return x;
  Obj *t = new_lvar(ty);
  *pre = cx_join(*pre, new_binary(ND_ASSIGN, new_var_node(t, x->tok), x, x->tok));
  return new_var_node(t, x->tok);
}

static Node *cx_again(Node *x) {
  if (fnctx && x->kind == ND_VAR)
    return new_var_node(x->m.var, x->tok);
  if (fnctx && x->kind == ND_NUM) {
    Node *n = new_node(ND_NUM, x->tok);
    n->ty = x->ty;
    n->num = x->num;
    return n;
  }
  return x;   // 関数の外では定数の計算が読むだけなので、同じ節でよい
}

static Obj *cx_runtime_fn(const char *name, Type *elem) {
  HashEntry *ent = hashmap_get_or_insert(&symbols, (char *)name, strlen(name));
  Obj *fn = ent->val;
  if (fn)
    return fn;
  Type *ty = func_type(TY_FUNC, complex_type(elem, NULL));
  Obj head = {0};
  Obj *cur = &head;
  for (int i = 0; i < 4; i++) {
    cur = cur->param_next = calloc(1, sizeof(Obj));
    cur->kind = OBJ_LOCAL;
    cur->ty = elem;
  }
  ty->param_list = head.param_next;
  fn = ent->val = new_gvar((char *)name, ty);
  return fn;
}

// __mulXc3・__divXc3 を呼ぶ（a・b は要素の型にしてある）
static Node *cx_call(NodeKind op, Type *e, Node *a0, Node *a1, Node *b0, Node *b1, Token *tok) {
  const char *name;
  switch (e->kind) {
  case TY_FLOAT:  name = op == ND_MUL ? "__mulsc3" : "__divsc3"; break;
  case TY_DOUBLE: name = op == ND_MUL ? "__muldc3" : "__divdc3"; break;
  default:        name = op == ND_MUL ? "__multc3" : "__divtc3"; break;
  }
  Obj *fn = cx_runtime_fn(name, e);
  Node *n = new_node(ND_FUNCALL, tok);
  n->call.expr = new_var_node(fn, tok);
  n->call.expr->ty = fn->ty;
  n->ty = fn->ty->return_ty;
  n->is_nonlval = true;
  Node *args[4] = {a0, a1, b0, b1};
  Obj head = {0};
  Obj *cur = &head;
  for (int i = 0; i < 4; i++) {
    add_type(args[i]);
    cur = cur->param_next = alloc_ast_var(e);
    cur->arg_expr = args[i];
  }
  n->call.args = head.param_next;
  prepare_funcall(n, scope);
  n->call.rtn_buf = new_lvar(n->ty);
  return n;
}

// add_type から: 複素数の演算を書き換える
bool cx_lower(Node *node) {
  Token *tok = node->tok;
  NodeKind kind = node->kind;

  if (kind == ND_NEG || kind == ND_POS || kind == ND_BITNOT) {
    Type *ty = unqual(node->m.lhs->ty);
    CxVal a = cx_parts(node->m.lhs);
    CxVal r = {.pre = a.pre, .re = a.re, .im = a.im};
    if (kind == ND_NEG)
      r.re = new_unary(ND_NEG, a.re, tok);
    if (kind != ND_POS)
      r.im = new_unary(ND_NEG, a.im, tok);
    cx_make(node, ty, r);
    return true;
  }

  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  for (int i = 0; i < 2; i++) {
    Node *x = i ? rhs : lhs;
    if (!cx_involved(x->ty) && !is_numeric(x->ty))
      error_tok(x->tok, "invalid operands to a complex operation");
  }
  if (kind != ND_ADD && kind != ND_SUB && kind != ND_MUL && kind != ND_DIV &&
      kind != ND_EQ && kind != ND_NE)
    error_tok(tok, "invalid operands to a complex operation");

  Type *ty = cx_common_type(lhs->ty, rhs->ty);
  Type *e = cx_elem(ty);
  CxVal a = cx_parts(lhs);
  CxVal b = cx_parts(rhs);
  a.re = new_cast(a.re, e);
  b.re = new_cast(b.re, e);
  if (a.im)
    a.im = new_cast(a.im, e);
  if (b.im)
    b.im = new_cast(b.im, e);
  CxVal r = {.pre = cx_join(a.pre, b.pre)};

  switch (kind) {
  case ND_EQ:
  case ND_NE: {
    Node *im_eq;
    if (a.im && b.im)
      im_eq = new_binary(ND_EQ, a.im, b.im, tok);
    else
      im_eq = new_binary(ND_EQ, a.im ? a.im : b.im, cx_zero(e, tok), tok);
    Node *res = new_binary(ND_LOGAND, new_binary(ND_EQ, a.re, b.re, tok), im_eq, tok);
    if (kind == ND_NE)
      res = new_unary(ND_NOT, res, tok);
    res = cx_seq(r.pre, res);
    add_type(res);
    Node *next = node->next;
    *node = *res;
    node->next = next;
    return true;
  }
  case ND_ADD:
  case ND_SUB:
    r.re = new_binary(kind, a.re, b.re, tok);
    if (a.im && b.im)
      r.im = new_binary(kind, a.im, b.im, tok);
    else if (a.im)
      r.im = a.im;
    else
      r.im = kind == ND_ADD ? b.im : new_unary(ND_NEG, b.im, tok);
    break;
  case ND_MUL:
  case ND_DIV:
    if (a.im && b.im || (kind == ND_DIV && !a.im)) {
      // 両方が複素数（実数 ÷ 複素数も）: 関数で
      CxVal *sa = cx_save(a), *sb = cx_save(b);
      if (!fnctx) {
        r = (CxVal){.op = kind, .a = sa, .b = sb};
        node->ty = ty;
        node->kind = ND_STMT_EXPR;
        node->blk.body = node->blk.result = NULL;
        node->cx = cx_save(r);
        return true;
      }
      Node *call = cx_call(kind, e, a.re, a.im ? a.im : cx_zero(e, tok), b.re, b.im, tok);
      CxVal c = cx_parts(call);
      r.pre = cx_join(r.pre, c.pre);
      r.re = c.re;
      r.im = c.im;
      r.op = kind;
      r.a = sa;
      r.b = sb;
      break;
    }
    // 片方が実数: 成分ごと
    if (!a.im) {
      Node *s = cx_once(&r.pre, a.re, e);
      r.re = new_binary(kind, s, b.re, tok);
      r.im = new_binary(kind, cx_again(s), b.im, tok);
    } else {
      Node *s = cx_once(&r.pre, b.re, e);
      r.re = new_binary(kind, a.re, s, tok);
      r.im = new_binary(kind, a.im, cx_again(s), tok);
    }
    break;
  default:
    internal_error();
  }
  cx_make(node, ty, r);
  return true;
}

// new_cast から: 複素数との変換
Node *cx_convert(Node *expr, Type *ty) {
  Token *tok = expr->tok;
  if (ty->is_complex) {
    if (cx_involved(expr->ty) && unqual(expr->ty) == ty)
      return expr;
    if (!cx_involved(expr->ty) && !is_numeric(expr->ty) && expr->ty->kind != TY_BITINT)
      error_tok(tok, "invalid cast");
    CxVal v = cx_parts(expr);
    return cx_new(ty, (CxVal){.pre = v.pre, .re = v.re, .im = v.im}, tok);
  }
  if (ty->kind == TY_BOOL) {
    CxVal v = cx_parts(expr);
    if (v.op && !fnctx)
      error_tok(tok, "initializer element is not a constant expression");
    Type *e = cx_elem(unqual(expr->ty));
    Node *n = new_binary(ND_LOGOR, new_binary(ND_NE, v.re, cx_zero(e, tok), tok),
                         new_binary(ND_NE, v.im, cx_zero(e, tok), tok), tok);
    return new_cast(cx_seq(v.pre, n), ty_bool);
  }
  if (is_numeric(ty) || ty->kind == TY_BITINT) {
    CxVal v = cx_parts(expr);
    if (v.op && !fnctx)
      error_tok(tok, "initializer element is not a constant expression");
    return new_cast(cx_seq(v.pre, v.re), ty);
  }
  error_tok(tok, "invalid cast");
}

// 虚数の定数（1.0i）
Node *cx_imag_literal(Node *num) {
  Type *e = num->ty;
  if (!is_flonum(e))
    e = ty_double;
  return cx_new(complex_type(e, num->tok), (CxVal){.re = cx_zero(e, num->tok), .im = num},
                num->tok);
}

// __real__・__imag__
Node *cx_real_imag(Node *e, bool im, Token *tok) {
  add_type(e);
  if (!cx_involved(e->ty)) {
    if (!is_numeric(e->ty))
      error_tok(tok, "invalid operand");
    if (!im)
      return e;
    return cx_seq(e, new_cast(new_num(0, tok), unqual(e->ty)));
  }
  if (!e->cx && !e->is_nonlval &&
      (e->kind == ND_VAR || e->kind == ND_DEREF || e->kind == ND_MEMBER))
    return cx_member(e, im, tok);   // 左辺値（__real__ z = 1 が書ける。GCC と同じ）
  CxVal v = cx_parts(e);
  if (v.op && !fnctx)
    error_tok(tok, "initializer element is not a constant expression");
  return cx_seq(v.pre, im ? v.im : v.re);
}

// __builtin_complex(re, im)（<complex.h> の CMPLX）
Node *cx_builtin_complex(Token **rest, Token *tok) {
  Token *start = tok;
  tok = skip_tk(tok->next, TK_LPAREN);
  Node *re = assign(&tok, tok);
  tok = skip_tk(tok, TK_COMMA);
  Node *im = assign(&tok, tok);
  *rest = skip_tk(tok, TK_RPAREN);
  add_type(re);
  add_type(im);
  Type *e = unqual(re->ty);
  if (!is_flonum(e) || e->kind != unqual(im->ty)->kind)
    error_tok(start, "__builtin_complex needs two arguments of the same floating type");
  return cx_new(complex_type(e, start), (CxVal){.re = re, .im = im}, start);
}

// 複合代入（z += w など）: p = &左辺; *p = *p 演算 右辺
Node *cx_arith_assign(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
  if (kind != ND_ADD && kind != ND_SUB && kind != ND_MUL && kind != ND_DIV)
    error_tok(tok, "invalid operands to a complex operation");
  if (lhs->kind == ND_VAR) {
    Node *n = new_binary(ND_ASSIGN, lhs,
                         new_binary(kind, new_var_node(lhs->m.var, tok), rhs, tok), tok);
    n->is_nonlval = true;
    return n;
  }
  Obj *p = new_lvar(pointer_to(lhs->ty));
  Node *pre = new_binary(ND_ASSIGN, new_var_node(p, tok), new_unary(ND_ADDR, lhs, tok), tok);
  Node *val = new_binary(kind, new_unary(ND_DEREF, new_var_node(p, tok), tok), rhs, tok);
  Node *n = new_binary(ND_ASSIGN, new_unary(ND_DEREF, new_var_node(p, tok), tok), val, tok);
  n = new_binary(ND_COMMA, pre, n, tok);
  n->is_nonlval = true;
  return n;
}

// 定数の計算（大域・静的な変数の初期化子）
static void cx_eval(CxVal *v, Type *e, long_double_t *re, long_double_t *im) {
  if (v->op) {
    long_double_t ar, ai, br, bi;
    cx_eval(v->a, e, &ar, &ai);
    cx_eval(v->b, e, &br, &bi);
    if (v->op == ND_MUL) {
      *re = eval_fp_cast(ar * br - ai * bi, e);
      *im = eval_fp_cast(ar * bi + ai * br, e);
    } else {
      long_double_t d = br * br + bi * bi;
      *re = eval_fp_cast((ar * br + ai * bi) / d, e);
      *im = eval_fp_cast((ai * br - ar * bi) / d, e);
    }
    return;
  }
  if (v->pre)
    error_tok(v->re->tok, "initializer element is not a constant expression");
  *re = eval_fp_cast(eval_double(v->re), e);
  *im = v->im ? eval_fp_cast(eval_double(v->im), e) : 0;
}

static void cx_store(char *buf, Type *e, long_double_t v) {
  FPVal f = {0};
  switch (e->kind) {
  case TY_FLOAT:  f.f = (float)v; break;
  case TY_DOUBLE: f.d = (double)v; break;
  default:        f.ld = v; break;
  }
  memcpy(buf, &f, e->size);
}

void cx_write_const(Node *node, char *buf, Type *ty) {
  add_type(node);
  if (!node->cx)
    error_tok(node->tok, "initializer element is not a constant expression");
  Type *e = cx_elem(unqual(ty));
  CxVal *v = node->cx;
  if (!v->op && !v->pre) {
    // NaN・inf の定数（__builtin_nan など）もそのまま書けるよう eval_fp で
    FPVal f = {0};
    eval_fp(new_cast(v->re, e), &f);
    memcpy(buf, &f, e->size);
    FPVal g = {0};
    if (v->im)
      eval_fp(new_cast(v->im, e), &g);
    memcpy(buf + e->size, &g, e->size);
    return;
  }
  long_double_t re, im;
  cx_eval(v, e, &re, &im);
  cx_store(buf, e, re);
  cx_store(buf + e->size, e, im);
}
