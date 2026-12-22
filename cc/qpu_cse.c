// OpenMP の target を GPU に: 同じ計算を 2 回しない（CSE）

#include "qpu_int.h"

// ---- 同じ計算を 2 回しない（CSE） ----
// 変数と定数だけの + - * の式の鍵（"(*f v0x.. v0x..)"）と入力の変数。そうでなければ false
static bool qg_ckey(QGen *g, Node *n, OmpStr *k, Obj **dep, int *ndep) {
  add_type(n);
  FPVal fv;
  int64_t iv;
  if (qg_is_f32(n->ty) && is_const_fp(n, &fv)) {
    omp_addf(k, "f%x", fv.chunk32[0]);
    return true;
  }
  if (qg_is_i32(n->ty) && is_const_expr(n, &iv)) {
    omp_addf(k, "i%x", (uint32_t)iv);
    return true;
  }
  switch (n->kind) {
  case ND_VAR: {
    Obj *v = n->m.var;
    if (!(qg_is_f32(v->ty) || qg_is_i32(v->ty)) || (v->ty->qual & Q_VOLATILE))
      return false;
    for (int i = 0; i < *ndep; i++)
      if (dep[i] == v)
        goto found;
    if (*ndep == QG_MAX_DEP)
      return false;
    dep[(*ndep)++] = v;
  found:
    omp_addf(k, "v%p", (void *)v);
    return true;
  }
  case ND_CAST:
    add_type(n->m.lhs);
    if (!((qg_is_i32(n->ty) && qg_is_i32(n->m.lhs->ty)) || (qg_is_f32(n->ty) && qg_is_f32(n->m.lhs->ty))))
      return false;
    return qg_ckey(g, n->m.lhs, k, dep, ndep);
  case ND_ADD:
  case ND_SUB:
  case ND_MUL: {
    if (!qg_is_f32(n->ty) && !qg_is_i32(n->ty))
      return false;
    OmpStr a = {0}, b = {0};
    bool ok = qg_ckey(g, n->m.lhs, &a, dep, ndep) && qg_ckey(g, n->m.rhs, &b, dep, ndep);
    if (ok) {
      const char *x = a.p, *y = b.p;
      if (n->kind != ND_SUB && strcmp(x, y) > 0)    // + と * は入れ替えても同じ
        x = b.p, y = a.p;
      omp_addf(k, "(%c%c %s %s)", n->kind == ND_ADD ? '+' : n->kind == ND_SUB ? '-' : '*', qg_is_f32(n->ty) ? 'f' : 'i',
               x, y);
    }
    free(a.p);
    free(b.p);
    return ok;
  }
  default:
    return false;
  }
}

static void qg_cse_count_e(QGen *g, Node *e) {
  if (!e)
    return;
  add_type(e);
  if (e->kind == ND_ADD || e->kind == ND_SUB || e->kind == ND_MUL) {
    OmpStr k = {0};
    Obj *dep[QG_MAX_DEP];
    int nd = 0;
    if (qg_ckey(g, e, &k, dep, &nd)) {
      int i = 0;
      while (i < g->ncsek && strcmp(g->csek[i], k.p))
        i++;
      if (i < g->ncsek) {
        g->csek_count[i]++;
        free(k.p);
      } else if (i < QG_MAX_CSEK) {
        g->csek[i] = k.p;
        g->csek_count[i] = 1;
        g->csek_node[i] = e;
        g->ncsek++;
      } else {
        free(k.p);
      }
    } else {
      free(k.p);
    }
  }
  switch (e->kind) {
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
  case ND_SHL: case ND_SHR: case ND_SAR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_LOGAND: case ND_LOGOR: case ND_ASSIGN: case ND_ARITH_ASSIGN: case ND_COMMA: case ND_CHAIN:
  case ND_POST_INCDEC:
    qg_cse_count_e(g, e->m.lhs);
    qg_cse_count_e(g, e->m.rhs);
    break;
  case ND_CAST: case ND_NEG: case ND_POS: case ND_NOT: case ND_BITNOT: case ND_DEREF:
    qg_cse_count_e(g, e->m.lhs);
    break;
  case ND_COND:
    qg_cse_count_e(g, e->ctrl.cond);
    qg_cse_count_e(g, e->ctrl.then);
    qg_cse_count_e(g, e->ctrl.els);
    break;
  case ND_FUNCALL:
    for (Obj *a = e->call.args; a; a = a->param_next)
      qg_cse_count_e(g, a->arg_expr);
    break;
  default:
    break;
  }
}

// 1 回目の前に: 本体の木で、計算の種類ごとに出てくる数を数える
void qg_cse_count(QGen *g, Node *n) {
  for (; n; n = n->next) {
    switch (n->kind) {
    case ND_BLOCK:
      qg_cse_count(g, n->blk.body);
      break;
    case ND_EXPR_STMT:
      qg_cse_count_e(g, n->m.lhs);
      break;
    case ND_IF:
      qg_cse_count_e(g, n->ctrl.cond);
      qg_cse_count(g, n->ctrl.then);
      qg_cse_count(g, n->ctrl.els);
      break;
    case ND_FOR:
    case ND_DO:
      if (n->kind == ND_FOR)
        qg_cse_count(g, n->ctrl.for_init);
      qg_cse_count_e(g, n->ctrl.cond);
      if (n->kind == ND_FOR)
        qg_cse_count_e(g, n->ctrl.for_inc);
      qg_cse_count(g, n->ctrl.then);
      break;
    default:
      break;
    }
  }
}

// 2 回以上出るものを選び、レジスタを取る（1 回目・2 回目の始めに）
void qg_cse_select(QGen *g) {
  g->ncse = 0;
  g->cse_valid = 0;
  for (int i = 0; i < g->ncsek && g->ncse < QG_MAX_CSE; i++) {
    if (g->csek_count[i] < 2)
      continue;
    int c = g->ncse;
    Obj *dep[QG_MAX_DEP];
    int nd = 0;
    OmpStr k = {0};
    qg_ckey(g, g->csek_node[i], &k, dep, &nd);
    free(k.p);
    g->cse_k[c] = i;
    g->cse_ndep[c] = nd;
    memcpy(g->cse_dep[c], dep, sizeof dep);
    g->cse_reg[c] = qg_alloc(g, -1);
    if (g->cse_reg[c] < 0)
      return;
    g->ncse++;
  }
}

// n が選んだものなら、その番号（でなければ -1）
int qg_cse_find(QGen *g, Node *n) {
  if (!g->ncse || !(n->kind == ND_ADD || n->kind == ND_SUB || n->kind == ND_MUL))
    return -1;
  OmpStr k = {0};
  Obj *dep[QG_MAX_DEP];
  int nd = 0;
  int r = -1;
  if (qg_ckey(g, n, &k, dep, &nd))
    for (int c = 0; c < g->ncse; c++)
      if (!strcmp(g->csek[g->cse_k[c]], k.p))
        r = c;
  free(k.p);
  return r;
}
