// OpenMP の target を GPU に: 変数の置き場所

#include "qpu_int.h"

int qg_binop(QGen *g, const char *op, int a, int b) {
  if (a < 0 || b < 0)
    return -1;
  qg_consume(g, a);
  qg_consume(g, b);
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, b);
  return dst;
}

int qg_unop(QGen *g, const char *op, int a) {
  if (a < 0)
    return -1;
  qg_consume(g, a);
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, -1);
  return dst;
}

static int qg_local(QGen *g, Obj *v) {
  for (int i = 0; i < g->nloc; i++)
    if (g->loc[i] == v)
      return i;
  return -1;
}

// 本体の変数・private・reduction の変数の置き場所（なければ作る）
int qg_home(QGen *g, Obj *v) {
  int i = qg_local(g, v);
  if (i >= 0)
    return g->loc_reg[i];
  if (g->nloc == QG_MAX_LOC)
    return qg_fail(g, "too many variables"), -1;
  // int（数・添字）は A に: 即値・外の変数（B）と一緒に読めることが多い。float は交互に（2 つの変数どうしの演算）
  int r = qg_alloc(g, qg_is_f32(v->ty) ? -1 : 0);
  if (r < 0)
    return -1;
  g->loc[g->nloc] = v;
  g->loc_reg[g->nloc++] = r;
  return r;
}

// reduction の変数を初めて見たとき（置き場所を作り、前置きで初めの値にする）
int qg_red_var(QGen *g, Node *n, int k) {
  Obj *v = n->m.var;
  for (int r = 0; r < g->nred; r++)
    if (g->red_obj[r] == v)
      return g->red_home[r];
  const char *op = g->red->op[k];
  bool f = qg_is_f32(v->ty);
  if (!f && !qg_is_i32(v->ty))
    return qg_fail(g, "the GPU reduces only float, int and unsigned"), -1;
  int code = !strcmp(op, "+") || !strcmp(op, "-") ? 0 : !strcmp(op, "*") ? 1 : !strcmp(op, "min") ? 2
             : !strcmp(op, "max") ? 3 : !strcmp(op, "&") ? 4 : !strcmp(op, "|") ? 5 : !strcmp(op, "^") ? 6 : -1;
  if (code < 0 || (code == 1 && !f) || (code >= 4 && f) || (code >= 2 && code <= 3 && v->ty->is_unsigned))
    return qg_fail(g, "this reduction (not on the GPU)"), -1;
  if (g->nred == QG_MAX_RED)
    return qg_fail(g, "too many reductions"), -1;
  int r = g->nred++;
  g->red_obj[r] = v;
  g->red_tok[r] = n->tok;
  g->red_op[r] = code;
  g->red_float[r] = f;
  g->red_home[r] = qg_home(g, v);
  g->red_addr[r] = qg_alloc(g, 0);
  return g->red_home[r];
}

uint32_t qg_red_identity(int code, bool f) {
  switch (code) {
  case 1: return 0x3f800000u;                    // 1.0f
  case 2: return f ? 0x7f800000u : 0x7fffffffu;  // +inf、INT_MAX
  case 3: return f ? 0xff800000u : 0x80000000u;  // -inf、INT_MIN
  case 4: return 0xffffffffu;
  default: return 0;
  }
}

int qg_var(QGen *g, Node *n) {
  Obj *v = n->m.var;
  int d = qg_lane(g, v);
  if (d >= 0)
    return g->lane_reg[d];
  if (qg_is_body_local(g, v) || qg_is_priv(g, n)) {
    int i = qg_local(g, v);
    if (i < 0)
      return qg_fail(g, "a variable is read before it is set"), -1;
    return g->loc_reg[i];
  }
  int k = qg_red_index(g, n);
  if (k >= 0)
    return qg_red_var(g, n, k);
  if (!(qg_is_f32(v->ty) || qg_is_i32(v->ty)) || (v->ty->qual & Q_VOLATILE))
    return qg_fail(g, "the GPU reads only float, int and unsigned variables from outside the loop"), -1;
  for (int s = 0; s < g->nsc; s++)
    if (g->sc[s] == v)
      return g->sc_reg[s];
  if (g->nsc == QG_MAX_SC)
    return qg_fail(g, "too many variables from outside the loop"), -1;
  int s = g->nsc++;
  g->sc[s] = v;
  g->sc_tok[s] = n->tok;
  g->sc_reg[s] = qg_alloc(g, 1);
  return g->sc_reg[s];
}
