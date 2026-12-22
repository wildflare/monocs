// OpenMP の target を GPU に: 文

#include "qpu_int.h"

static bool qg_has_jump(Node *n);

static bool qg_has_jump1(Node *n) {
  switch (n->kind) {
  case ND_BREAK:
  case ND_CONT:
    return true;
  case ND_BLOCK:
    return qg_has_jump(n->blk.body);
  case ND_IF:
    return qg_has_jump(n->ctrl.then) || qg_has_jump(n->ctrl.els);
  default:
    return false;
  }
}

// 文に break・continue があるか（入れ子のループの中のものは除く）
static bool qg_has_jump(Node *n) {
  for (; n; n = n->next)
    if (qg_has_jump1(n))
      return true;
  return false;
}

// 値を使わない式（文・for の 3 つ目）。x++ は slimcc では (x += 1) - 1 の形なので、引く分は計算しない
static void qg_effect(QGen *g, Node *e, int cur) {
  add_type(e);
  if (e->kind == ND_CAST)
    e = e->m.lhs;
  if (e->kind == ND_ADD && e->m.lhs->kind == ND_ARITH_ASSIGN && e->m.rhs->kind == ND_NUM)
    e = e->m.lhs;
  qg_expr(g, e, cur);
}

void qg_branch(QGen *g, const char *cond, const char *label) {
  char line[64];
  snprintf(line, sizeof line, "brr%s -, %s", cond, label);
  qg_raw(g, line);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
}

// どの要素も動いていなければ飛ばす
static void qg_skip_if_none(QGen *g, int mask, const char *label) {
  qg_flags_of(g, mask);
  qg_branch(g, ".allz", label);
}

static bool qg_if(QGen *g, Node *n, int cur) {
  int ones = cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur;
  int then_m = qg_alloc(g, -1);
  if (then_m < 0 || ones < 0)
    return false;
  int mark = g->ntemps;
  qg_op(g, "mov", then_m, ones, -1);
  qg_clear_false(g, then_m, n->ctrl.cond, cur);
  int else_m = -1;
  if (n->ctrl.els) {
    else_m = qg_alloc(g, -1);
    if (else_m < 0)
      return false;
    int t = qg_unop(g, "not", then_m);
    qg_op(g, "and", else_m, ones, t);
  }
  qg_release(g, mark);
  char skip[24];
  qg_newlabel(g, skip, sizeof skip, "then_end");
  qg_skip_if_none(g, then_m, skip);
  unsigned before = g->cse_valid;
  qg_stmts(g, n->ctrl.then, then_m);
  qg_label(g, skip);
  g->cse_valid &= before;      // 飛ばした道と通った道の両方で有効なもの
  qg_forget_arrays(g);
  if (else_m >= 0) {
    qg_newlabel(g, skip, sizeof skip, "else_end");
    qg_skip_if_none(g, else_m, skip);
    before = g->cse_valid;
    qg_stmts(g, n->ctrl.els, else_m);
    qg_label(g, skip);
    g->cse_valid &= before;
    qg_forget_arrays(g);
  }
  qg_free(g, then_m);
  qg_free(g, else_m);
  return !g->why;
}

// for・while（ND_FOR）と do（ND_DO）
static bool qg_loop(QGen *g, Node *n, int cur) {
  if (g->nloops == QG_MAX_LOOP)
    return qg_fail(g, "loops nested too deeply");
  g->has_loop = true;
  bool is_do = n->kind == ND_DO;
  if (!is_do && n->ctrl.for_init)
    qg_stmts(g, n->ctrl.for_init, cur);
  int start = cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur;
  int loopm = qg_alloc(g, -1);
  if (loopm < 0 || start < 0)
    return false;
  bool jumps = qg_has_jump(n->ctrl.then);
  int iterm = jumps ? qg_alloc(g, -1) : loopm;
  if (iterm < 0)
    return false;
  qg_op(g, "mov", loopm, start, -1);
  qg_forget_arrays(g);
  // for・while は条件を前で 1 回調べ、後ろでも調べて戻る（戻りの分岐を 1 つにする）
  char head[24], exit[24];
  qg_newlabel(g, head, sizeof head, "loop_body");
  qg_newlabel(g, exit, sizeof exit, "loop_exit");
  int mark = g->ntemps;
  if (!is_do && n->ctrl.cond) {
    qg_clear_false(g, loopm, n->ctrl.cond, loopm);
    qg_release(g, mark);
    qg_skip_if_none(g, loopm, exit);
  }
  unsigned at_head = g->cse_valid;   // 頭で有効な計算（後ろから戻る前に、無効になったものを計算し直す）
  qg_flags_of(g, loopm);
  qg_label(g, head);
  g->flags_mask = loopm;    // 入ってくる道（前の調べ・後ろからの分岐）は、どちらもフラグがこのマスク
  if (jumps)
    qg_op(g, "mov", iterm, loopm, -1);
  g->loops[g->nloops++] = (QLoop){loopm, iterm};
  qg_stmts(g, n->ctrl.then, iterm);
  g->nloops--;
  qg_forget_arrays(g);
  if (!is_do && n->ctrl.for_inc) {
    mark = g->ntemps;
    qg_effect(g, n->ctrl.for_inc, loopm);
    qg_release(g, mark);
  }
  if (n->ctrl.cond) {
    mark = g->ntemps;
    qg_clear_false(g, loopm, n->ctrl.cond, loopm);
    qg_release(g, mark);
  }
  for (int c = 0; c < g->ncse && !g->why; c++)
    if ((at_head & ~g->cse_valid) >> c & 1) {
      mark = g->ntemps;
      qg_expr(g, g->csek_node[g->cse_k[c]], loopm);
      qg_release(g, mark);
    }
  qg_flags_of(g, loopm);
  qg_branch(g, ".anynz", head);
  qg_label(g, exit);
  g->cse_valid &= at_head;           // 前で飛んできた道（頭で有効だったもの）と、後ろから落ちてきた道
  qg_forget_arrays(g);
  if (iterm != loopm)
    qg_free(g, iterm);
  qg_free(g, loopm);
  return !g->why;
}

bool qg_stmts(QGen *g, Node *n, int cur) {
  for (; n && !g->why; n = n->next) {
    int mark = g->ntemps;
    switch (n->kind) {
    case ND_BLOCK:
      qg_stmts(g, n->blk.body, cur);
      break;
    case ND_EXPR_STMT:
      qg_effect(g, n->m.lhs, cur);
      break;
    case ND_NULL_STMT:
    case ND_NULL_EXPR:
      break;
    case ND_IF:
      qg_if(g, n, cur);
      break;
    case ND_FOR:
    case ND_DO:
      qg_loop(g, n, cur);
      break;
    case ND_BREAK:
    case ND_CONT: {
      if (!g->nloops)
        return qg_fail(g, "break or continue outside a loop");
      QLoop *l = &g->loops[g->nloops - 1];
      int t = qg_unop(g, "not", cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur);
      if (t < 0)
        break;
      if (n->kind == ND_BREAK)
        qg_op(g, "and", l->loop, l->loop, t);
      if (l->iter != l->loop)
        qg_op(g, "and", l->iter, l->iter, t);
      break;
    }
    default:
      qg_fail(g, "this statement (not on the GPU)");
    }
    qg_release(g, mark);
    // break・continue で抜けた要素は、この後の文を動かさない
    if (g->nloops && cur != QG_ALL && qg_has_jump1(n)) {
      QLoop *l = &g->loops[g->nloops - 1];
      if (cur != l->iter)
        qg_op(g, "and", cur, cur, l->iter);
    }
  }
  return !g->why;
}
