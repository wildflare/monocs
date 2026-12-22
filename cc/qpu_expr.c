// OpenMP の target を GPU に: 式と条件

#include "qpu_int.h"

static const char *const qg_sfx[] = {".ifz", ".ifnz", ".ifn", ".ifnn"};

static int qg_flags(QGen *g, Node *n, int cur);

// 変数・配列に v を書く（cur のマスクの要素だけ）
static int qg_assign_to(QGen *g, Node *lhs, int v, int cur) {
  if (v < 0)
    return -1;
  if (lhs->kind == ND_VAR && qg_lane(g, lhs->m.var) < 0 &&
      (qg_is_body_local(g, lhs->m.var) || qg_is_priv(g, lhs) || qg_red_index(g, lhs) >= 0)) {
    if (!(qg_is_f32(lhs->ty) || qg_is_i32(lhs->ty)))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    int k = qg_red_index(g, lhs);
    int home = k >= 0 ? qg_red_var(g, lhs, k) : qg_home(g, lhs->m.var);
    if (home < 0)
      return -1;
    qg_cse_kill(g, lhs->m.var);
    if (cur == QG_ALL) {
      if (!qg_retarget(g, v, home, ""))
        qg_op(g, "mov", home, v, -1);
    } else if (!(g->flags_mask == cur && qg_retarget(g, v, home, ".ifnz"))) {
      qg_flags_of(g, cur);
      qg_op2(g, "mov", ".ifnz", false, home, v, -1);
    }
    return home;
  }
  if (lhs->kind == ND_DEREF) {
    const char *why = g->why;
    int j = qg_index(g, lhs->m.lhs, lhs->ty);
    if (j < 0 && !why && g->why && !strcmp(g->why, QG_INDEX_MSG)) {
      g->why = NULL;    // 続いた番地でなければ、1 つずつ DMA で書く
      return qg_scatter(g, lhs->m.lhs, lhs->ty, v, cur);
    }
    if (j < 0)
      return -1;
    qg_store(g, j, v, cur);
    return v;
  }
  if (lhs->kind == ND_VAR)
    return qg_fail(g, "the loop writes a variable from outside the loop (use reduction or private)"), -1;
  return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
}

// 式に書き込み・呼び出しがあるか（?: と && || の右は、両方を計算するので）
static bool qg_has_effect(Node *n) {
  if (!n)
    return false;
  switch (n->kind) {
  case ND_ASSIGN:
  case ND_ARITH_ASSIGN:
  case ND_POST_INCDEC:
  case ND_FUNCALL:
  case ND_STMT_EXPR:
    return true;
  case ND_VAR:
  case ND_NUM:
    return false;
  case ND_COND:
    return qg_has_effect(n->ctrl.cond) || qg_has_effect(n->ctrl.then) || qg_has_effect(n->ctrl.els);
  default:
    return qg_has_effect(n->m.lhs) || qg_has_effect(n->m.rhs);
  }
}

static bool qg_is_cmp(Node *e) {
  return e->kind == ND_EQ || e->kind == ND_NE || e->kind == ND_LT || e->kind == ND_LE || e->kind == ND_GT ||
         e->kind == ND_GE || e->kind == ND_NOT || e->kind == ND_LOGAND || e->kind == ND_LOGOR;
}

// 0・1 の int にする
static int qg_bool(QGen *g, Node *n, int cur) {
  if (n->kind == ND_LOGAND || n->kind == ND_LOGOR) {
    if (qg_has_effect(n->m.rhs))
      return qg_fail(g, "&& and || with side effects on the right (not on the GPU)"), -1;
    int a = qg_bool(g, n->m.lhs, cur);
    return qg_binop(g, n->kind == ND_LOGAND ? "and" : "or", a, qg_bool(g, n->m.rhs, cur));
  }
  int zero = qg_const(g, 0), one = qg_const(g, 1);
  int d = qg_temp(g);
  if (d < 0 || zero < 0 || one < 0)
    return -1;
  qg_op(g, "mov", d, zero, -1);
  int p = qg_flags(g, n, cur);
  if (p < 0)
    return -1;
  qg_op2(g, "mov", qg_sfx[p], false, d, one, -1);
  return d;
}

// 条件の式のフラグを立てる。「真」を表す条件を返す（失敗は -1）
static int qg_flags(QGen *g, Node *n, int cur) {
  if (g->why)
    return -1;
  add_type(n);
  switch (n->kind) {
  case ND_NOT: {
    int p = qg_flags(g, n->m.lhs, cur);
    return p < 0 ? -1 : (int)qg_pnot((QPred)p);
  }
  case ND_LOGAND:
  case ND_LOGOR: {
    int b = qg_bool(g, n, cur);
    if (b < 0)
      return -1;
    qg_op2(g, "mov", "", true, -1, b, -1);
    return P_NZ;
  }
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: {
    Node *l = n->m.lhs, *r = n->m.rhs;
    add_type(l);
    add_type(r);
    Type *t = l->ty;
    bool eq = n->kind == ND_EQ || n->kind == ND_NE;
    // a > b は b < a、a <= b は !(b < a)、a >= b は !(a < b)
    bool swap = n->kind == ND_GT || n->kind == ND_LE;
    bool negate = n->kind == ND_GE || n->kind == ND_LE || n->kind == ND_NE;
    if (qg_is_f32(t) && qg_is_f32(r->ty)) {
      int a = qg_expr(g, swap ? r : l, cur);
      int b = qg_expr(g, swap ? l : r, cur);
      if (a < 0 || b < 0)
        return -1;
      qg_op2(g, "fsub", "", true, -1, a, b);
      QPred p = eq ? P_Z : P_N;        // a - b == 0、a - b < 0
      return negate ? qg_pnot(p) : p;
    }
    if (qg_is_i32(t) && qg_is_i32(r->ty)) {
      int a = qg_expr(g, swap ? r : l, cur);
      int b = qg_expr(g, swap ? l : r, cur);
      if (a < 0 || b < 0)
        return -1;
      if (eq) {
        qg_op2(g, "sub", "", true, -1, a, b);
        return n->kind == ND_EQ ? P_Z : P_NZ;
      }
      if (t->is_unsigned) {    // 符号のビットを反転して、符号つきで比べる
        int sb = qg_const(g, 0x80000000u);
        a = qg_binop(g, "xor", a, sb);
        b = qg_binop(g, "xor", b, sb);
        if (a < 0 || b < 0)
          return -1;
      }
      // a < b は max(a, b) != a（引き算はあふれうるので使わない）
      int m = qg_temp(g);    // a はもう一度読むので、まだ返さない
      if (m < 0)
        return -1;
      qg_op(g, "max", m, a, b);
      qg_op2(g, "sub", "", true, -1, m, a);
      return negate ? P_Z : P_NZ;
    }
    return qg_fail(g, "comparisons of these types (the GPU compares float, int and unsigned)"), -1;
  }
  default: {
    Node *e = n;
    if (e->kind == ND_CAST && e->ty->kind == TY_BOOL)
      e = e->m.lhs;
    if (e != n && qg_is_cmp(e))
      return qg_flags(g, e, cur);
    int v = qg_expr(g, e, cur);
    if (v < 0)
      return -1;
    if (qg_is_f32(e->ty)) {    // -0.0 も偽
      int t = qg_binop(g, "and", v, qg_const(g, 0x7fffffffu));
      if (t < 0)
        return -1;
      v = t;
    } else if (!qg_is_i32(e->ty)) {
      return qg_fail(g, "conditions of this type (not on the GPU)"), -1;
    }
    qg_op2(g, "mov", "", true, -1, v, -1);
    return P_NZ;
  }
  }
}

// mask の要素のうち、条件が偽のものを 0 にする（&& は順に）
bool qg_clear_false(QGen *g, int mask, Node *cond, int cur) {
  add_type(cond);
  Node *e = cond;
  if (e->kind == ND_CAST && e->ty->kind == TY_BOOL)
    e = e->m.lhs;
  if (e->kind == ND_LOGAND && !qg_has_effect(e->m.rhs))
    return qg_clear_false(g, mask, e->m.lhs, cur) && qg_clear_false(g, mask, e->m.rhs, cur);
  int zero = qg_const(g, 0);
  int p = qg_flags(g, cond, cur);
  if (p < 0 || zero < 0)
    return false;
  qg_op2(g, "mov", qg_sfx[qg_pnot((QPred)p)], false, mask, zero, -1);
  return !g->why;
}

// sqrtf・fabsf・fminf・fmaxf（この翻訳単位で定義していないもの）
static int qg_call(QGen *g, Node *n, int cur) {
  Node *f = n->call.expr;
  if (f->kind != ND_VAR || f->m.var->ty->kind != TY_FUNC || f->m.var->is_definition || !f->m.var->name)
    return qg_fail(g, "a function call (not on the GPU; sqrtf, fabsf, fminf and fmaxf are)"), -1;
  const char *name = f->m.var->name;
  Obj *a1 = n->call.args, *a2 = a1 ? a1->param_next : NULL;
  int nargs = !a1 ? 0 : !a2 ? 1 : a2->param_next ? 3 : 2;
  bool one = !strcmp(name, "sqrtf") || !strcmp(name, "fabsf");
  bool two = !strcmp(name, "fminf") || !strcmp(name, "fmaxf");
  if (!qg_is_f32(n->ty) || !((one && nargs == 1) || (two && nargs == 2)))
    return qg_fail(g, "a function call (not on the GPU; sqrtf, fabsf, fminf and fmaxf are)"), -1;
  add_type(a1->arg_expr);
  if (two)
    add_type(a2->arg_expr);
  if (!qg_is_f32(a1->arg_expr->ty) || (two && !qg_is_f32(a2->arg_expr->ty)))
    return qg_fail(g, "a function call with these argument types (not on the GPU)"), -1;
  int x = qg_expr(g, a1->arg_expr, cur);
  if (!strcmp(name, "sqrtf"))
    return qg_sqrt(g, x);
  if (!strcmp(name, "fabsf"))
    return qg_binop(g, "and", x, qg_const(g, 0x7fffffffu));
  return qg_binop(g, name[1] == 'm' && name[2] == 'i' ? "fmin" : "fmax", x, qg_expr(g, a2->arg_expr, cur));
}

static int qg_cast(QGen *g, Node *n, int cur) {
  add_type(n->m.lhs);
  Type *to = n->ty, *from = n->m.lhs->ty;
  if (to->kind == TY_BOOL || (qg_is_i32(to) && from->kind == TY_BOOL)) {
    Node *e = n->m.lhs;
    if (from->kind == TY_BOOL && e->kind == ND_CAST)    // (int)(_Bool)x
      e = e->m.lhs;
    if (qg_is_cmp(e))
      return qg_bool(g, e, cur);
    return qg_bool(g, n->ty->kind == TY_BOOL ? n : e, cur);
  }
  if (qg_is_i32(to) && qg_is_i32(from))
    return qg_expr(g, n->m.lhs, cur);
  if (qg_is_f32(to) && qg_is_f32(from))
    return qg_expr(g, n->m.lhs, cur);
  if (qg_is_f32(to) && qg_is_i32(from)) {
    Node *src = qg_strip_int_casts(n->m.lhs);
    if (!from->is_unsigned && src->kind == ND_VAR && qg_lane(g, src->m.var) >= 0) {
      g->lane_small = true;    // I・X・Y は |値| < 2^24 なら itof で正確（ランタイムが確かめる）
      return qg_unop(g, "itof", qg_expr(g, n->m.lhs, cur));
    }
    return qg_i2f(g, qg_expr(g, n->m.lhs, cur), from->is_unsigned);
  }
  if (qg_is_i32(to) && qg_is_f32(from)) {
    if (to->is_unsigned)
      return qg_f2u(g, qg_expr(g, n->m.lhs, cur));
    return qg_unop(g, "ftoi", qg_expr(g, n->m.lhs, cur));
  }
  if (qg_is_f32(to) && from->kind == TY_DOUBLE) {
    Node *e = n->m.lhs;
    if (e->kind == ND_ADD || e->kind == ND_SUB || e->kind == ND_MUL) {
      const char *op = e->kind == ND_ADD ? "fadd" : e->kind == ND_SUB ? "fsub" : "fmul";
      int a = qg_f64_as_f32(g, e->m.lhs, cur);
      return qg_binop(g, op, a, qg_f64_as_f32(g, e->m.rhs, cur));
    }
    return qg_f64_as_f32(g, e, cur);
  }
  if (to->kind == TY_DOUBLE || from->kind == TY_DOUBLE)
    return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
  return qg_fail(g, "the GPU computes only float, int and unsigned (32-bit)"), -1;
}

// + - *: 決まったレジスタに置く共通の計算なら、それを使う（qg_cse_*）
static int qg_cse_arith(QGen *g, Node *n, int cur) {
  int c = qg_cse_find(g, n);
  if (c < 0)
    return qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
  if (g->cse_valid >> c & 1)
    return g->cse_reg[c];
  int v = qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
  if (v < 0)
    return -1;
  if (!qg_retarget(g, v, g->cse_reg[c], "")) {
    qg_op(g, "mov", g->cse_reg[c], v, -1);
    qg_consume(g, v);
  }
  g->cse_valid |= 1u << c;
  return g->cse_reg[c];
}

static int qg_arith_assign(QGen *g, Node *n, int cur) {
  Node *lhs = n->m.lhs;
  add_type(lhs);
  add_type(n->m.rhs);
  if (!((qg_is_f32(lhs->ty) && qg_is_f32(n->m.rhs->ty)) || (qg_is_i32(lhs->ty) && qg_is_i32(n->m.rhs->ty))))
    return qg_fail(g, "a compound assignment that mixes types (not yet on the GPU)"), -1;
  if (!(lhs->kind == ND_VAR || lhs->kind == ND_DEREF))
    return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
  return qg_assign_to(g, lhs, qg_arith(g, n->arith_kind, lhs->ty, lhs, n->m.rhs, cur), cur);
}

static int qg_post_incdec(QGen *g, Node *n, int cur) {
  Node *lhs = n->m.lhs;
  add_type(lhs);
  add_type(n->m.rhs);
  if (!(qg_is_f32(lhs->ty) || qg_is_i32(lhs->ty)) || !(lhs->kind == ND_VAR || lhs->kind == ND_DEREF))
    return qg_fail(g, "this ++ or -- (not on the GPU)"), -1;
  int old = qg_expr(g, lhs, cur);
  int keep = qg_temp(g);
  if (old < 0 || keep < 0)
    return -1;
  qg_op(g, "mov", keep, old, -1);     // 前の値（置き場所は書き換わる）
  qg_assign_to(g, lhs, qg_arith(g, ND_ADD, lhs->ty, lhs, n->m.rhs, cur), cur);
  return keep;
}

static int qg_cond(QGen *g, Node *n, int cur) {
  if (qg_has_effect(n->ctrl.then) || qg_has_effect(n->ctrl.els))
    return qg_fail(g, "?: with side effects (not on the GPU)"), -1;
  if (!(qg_is_f32(n->ty) || qg_is_i32(n->ty)))
    return qg_fail(g, "?: of this type (not on the GPU)"), -1;
  int a = qg_expr(g, n->ctrl.then, cur);
  int b = qg_expr(g, n->ctrl.els, cur);
  int d = qg_temp(g);
  if (a < 0 || b < 0 || d < 0)
    return -1;
  qg_op(g, "mov", d, b, -1);
  int p = qg_flags(g, n->ctrl.cond, cur);
  if (p < 0)
    return -1;
  qg_op2(g, "mov", qg_sfx[p], false, d, a, -1);
  return d;
}

int qg_expr(QGen *g, Node *n, int cur) {
  if (g->why)
    return -1;
  add_type(n);    // 文の式の型は、まだ付いていないことがある（コード生成の前に付ける）
  FPVal fv;
  int64_t iv;
  if (qg_is_f32(n->ty) && is_const_fp(n, &fv))
    return qg_const(g, fv.chunk32[0]);
  if (qg_is_i32(n->ty) && is_const_expr(n, &iv))
    return qg_const(g, (uint32_t)iv);
  switch (n->kind) {
  case ND_VAR:
    return qg_var(g, n);
  case ND_DEREF: {
    const char *why = g->why;
    int j = qg_index(g, n->m.lhs, n->ty);
    if (j < 0 && !why && g->why && !strcmp(g->why, QG_INDEX_MSG)) {
      g->why = NULL;    // 続いた番地でなければ、TMU で読む
      return qg_gather(g, n->m.lhs, n->ty, cur);
    }
    return j < 0 ? -1 : qg_load(g, j);
  }
  case ND_CAST:
    return qg_cast(g, n, cur);
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
    return qg_cse_arith(g, n, cur);
  case ND_DIV:
  case ND_REM:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    return qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
  case ND_POS:
    return qg_expr(g, n->m.lhs, cur);
  case ND_NEG:
    if (qg_is_f32(n->ty))   // 符号のビットを反転（-0.0 も C と同じ）
      return qg_binop(g, "xor", qg_expr(g, n->m.lhs, cur), qg_const(g, 0x80000000u));
    if (qg_is_i32(n->ty))
      return qg_binop(g, "sub", qg_const(g, 0), qg_expr(g, n->m.lhs, cur));
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  case ND_BITNOT:
    if (!qg_is_i32(n->ty))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    return qg_unop(g, "not", qg_expr(g, n->m.lhs, cur));
  case ND_ASSIGN:
    return qg_assign_to(g, n->m.lhs, qg_expr(g, n->m.rhs, cur), cur);
  case ND_ARITH_ASSIGN:
    return qg_arith_assign(g, n, cur);
  case ND_POST_INCDEC:
    return qg_post_incdec(g, n, cur);
  case ND_COMMA:
  case ND_CHAIN:
    qg_expr(g, n->m.lhs, cur);
    return qg_expr(g, n->m.rhs, cur);
  case ND_COND:
    return qg_cond(g, n, cur);
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
  case ND_NOT:
  case ND_LOGAND:
  case ND_LOGOR:
    return qg_bool(g, n, cur);
  case ND_FUNCALL:
    return qg_call(g, n, cur);
  default:
    return qg_fail(g, "this expression (not yet on the GPU)"), -1;
  }
}
