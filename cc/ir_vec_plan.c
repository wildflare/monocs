// 中間表現: ループのベクトル化の計画（本体の文を調べて、計算の節・読み書き・まとめの並びにする）

#include "ir_vec_int.h"

//
// 文
//
static bool ir_vec_is_red(VecPlan *P, Obj *var) {
  for (int i = 0; i < P->nreds; i++)
    if (P->reds[i].var == var)
      return true;
  return false;
}

// lv が、この回ではまだ代入していない 32 ビットの整数の変数か（まとめる先になりうる。ほかで読めば断る）
static bool ir_vec_red_var(VecPlan *P, Node *lv) {
  return lv->kind == ND_VAR && ir_is_ssa_node(lv) && lv->m.var != P->var && ir_vec_class(lv->ty) == VC_INT &&
         lv->ty->size == 4 && ir_vec_find_tmp(P, lv->m.var) < 0;
}

// var に節 v（レーンの幅 w。値そのもの）をまとめる
static bool ir_vec_reduce(VecPlan *P, Obj *var, int op, int v, int w, bool sub, bool cmp_signed) {
  if (P->mask >= 0 && op != VO_ADD)
    return false;
  if (v < 0 || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return false;
  int i = 0;
  while (i < P->nreds && P->reds[i].var != var)
    i++;
  if (i == P->nreds) {
    if (i == VEC_MAX_REDS)
      return false;
    P->reds[P->nreds++] = (VecRed){var, op, w, cmp_signed};
  } else if (P->reds[i].op != op || P->reds[i].w != w || P->reds[i].cmp_signed != cmp_signed) {
    return false;
  }
  P->steps[P->nsteps++] = (VecStep){VS_CALC, v, -1, i, sub};
  return true;
}

// 合計に式 e を足す・引く。1・2 バイトに収まる値は、隣どうしを足しながら 32 ビットにする（uadalp など）
static bool ir_vec_reduce_add(VecPlan *P, Obj *var, Node *e, bool sub) {
  if (ir_vec_class(e->ty) != VC_INT)
    return false;
  bool sign;
  int w = ir_vec_exact(ir_vec_range(P, e, 0), 1, ir_is_signed(e->ty), &sign);
  if (e->ty->size < 4 && w == 4)
    return false;
  int v = ir_vec_int(P, e, sub ? 4 : w, 0);
  if (P->mask >= 0 && v >= 0) {     // 成り立たない要素は 0 を足す
    int m = ir_vec_conv(P, P->mask, P->nodes[v].w, true);
    v = m < 0 ? -1 : ir_vec_op(P, VC_INT, P->nodes[v].w, VO_AND, v, m, -1);
  }
  if (w < 4 && !sub) {
    if (w == 1)
      v = ir_vec_op(P, VC_INT, 2, sign ? VO_SADDLP : VO_UADDLP, v, -1, -1);
    v = ir_vec_op(P, VC_INT, 4, sign ? VO_SADDLP : VO_UADDLP, v, -1, -1);
  }
  return ir_vec_reduce(P, var, VO_ADD, v, 4, sub, false);
}

// m = (x > m) ? x : m などの形なら x をまとめる
static bool ir_vec_reduce_minmax(VecPlan *P, Node *lv, Node *cond, Node *t, Node *f) {
  bool max, sign;
  Node *l, *r;
  if (!ir_vec_minmax(cond, t, f, &max, &l, &r))
    return false;
  Node *sl = ir_vec_strip_int(l), *sr = ir_vec_strip_int(r);
  bool ml = sl->kind == ND_VAR && sl->m.var == lv->m.var;
  Node *x = ml ? r : l, *m = ml ? sl : sr;
  if (m->kind != ND_VAR || m->m.var != lv->m.var)
    return false;
  int w = ir_vec_exact(ir_vec_range(P, x, 0), 1, ir_is_signed(x->ty), &sign);
  int op = max ? (sign ? VO_SMAX : VO_UMAX) : sign ? VO_SMIN : VO_UMIN;
  return ir_vec_reduce(P, lv->m.var, op, ir_vec_int(P, x, w, 0), w, false, ir_is_signed(x->ty));
}

// 値 v を左辺に入れる
static bool ir_vec_assign(VecPlan *P, Node *lv, VecVal v) {
  if (v.node < 0)
    return false;
  if (lv->kind == ND_VAR && ir_is_ssa_node(lv)) {
    if (ir_vec_is_red(P, lv->m.var))
      return false;
    int i = ir_vec_find_tmp(P, lv->m.var);
    if (P->mask >= 0) {     // この回に先に代入した値と選ぶ（なければ前の回の値が要る）
      if (i < 0)
        return false;
      VecVal old = P->tmp[i].v;
      VecClass cls = ir_vec_class(lv->ty);
      if (cls == VC_INT) {
        VecRange r = {MIN(old.r.lo, v.r.lo), MAX(old.r.hi, v.r.hi)};
        bool sign;
        int w = ir_vec_exact(r, 1, ir_is_signed(lv->ty), &sign);
        int a = ir_vec_use(P, v, w), b = a < 0 ? -1 : ir_vec_use(P, old, w);
        v = (VecVal){ir_vec_bsl(P, cls, w, P->mask, a, b), r};
      } else {
        v.node = ir_vec_bsl(P, cls, lv->ty->size, P->mask, v.node, old.node);
      }
      if (v.node < 0)
        return false;
    }
    if (i < 0) {
      if (P->ntmp == VEC_MAX_WRITTEN)
        return false;
      i = P->ntmp++;
      P->tmp[i].var = lv->m.var;
    }
    P->tmp[i].v = v;
    return true;
  }
  if ((lv->kind != ND_DEREF && lv->kind != ND_MEMBER) || P->mask >= 0)
    return false;     // 条件付きの書き込みは、書かないはずの所に書くことになるのでしない
  int r = ir_vec_new_ref(P, lv, true);
  if (r < 0 || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return false;
  P->steps[P->nsteps++] = (VecStep){VS_CALC, v.node, r, -1, false};
  return true;
}

// 代入の右辺 e の値。配列に書くならその幅で、変数に入れるなら値そのものを表せる幅で
static VecVal ir_vec_rhs(VecPlan *P, Node *lv, Node *e) {
  if (ir_vec_class(lv->ty) != VC_INT)
    return (VecVal){ir_vec_fp(P, e, 0)};
  VecVal v = {.r = ir_vec_range(P, e, 0)};
  bool sign;
  int w = lv->kind == ND_VAR ? ir_vec_exact(v.r, 1, ir_is_signed(e->ty), &sign) : lv->ty->size;
  if (w > e->ty->size)
    return (VecVal){-1};
  v.node = ir_vec_int(P, e, w, 0);
  return v;
}

// 値を使わない式から、void への変換と、後置の増減を「足してから戻す」にした外側（parse_expr.c の new_inc_dec）を外す
Node *ir_vec_strip_void(Node *e) {
  for (;;) {
    while (e && e->kind == ND_CAST && !e->dfr_from && !e->dfr_dest)
      e = e->m.lhs;
    if (!e || e->kind != ND_ADD || !e->m.rhs || e->m.rhs->kind != ND_NUM || e->dfr_from || e->dfr_dest)
      return e;
    Node *x = e->m.lhs;
    while (x->kind == ND_CAST)
      x = x->m.lhs;
    if (x->kind != ND_ARITH_ASSIGN)
      return e;
    e = x;
  }
}

static bool ir_vec_effect(VecPlan *P, Node *e) {
  e = ir_vec_strip_void(e);
  if (!e || e->dfr_from || e->dfr_dest)
    return false;
  switch (e->kind) {
  case ND_NULL_EXPR:
    return true;
  case ND_COMMA:
  case ND_CHAIN:
    return ir_vec_effect(P, e->m.lhs) && ir_vec_effect(P, e->m.rhs);
  case ND_ASSIGN: {
    Node *lv = e->m.lhs;
    VecClass cls = ir_vec_class(lv->ty);
    if (!cls || cls != ir_vec_class(e->m.rhs->ty) || lv->ty->size != e->m.rhs->ty->size)
      return false;
    if (ir_vec_red_var(P, lv)) {      // s = s + x、s = x + s、m = (x > m) ? x : m
      Node *r = ir_vec_strip_int(e->m.rhs);
      if (r->kind == ND_COND && ir_vec_reduce_minmax(P, lv, r->ctrl.cond, r->ctrl.then, r->ctrl.els))
        return true;
      if ((r->kind == ND_ADD || r->kind == ND_SUB) && r->ty->size == 4) {
        Node *a = ir_vec_strip_int(r->m.lhs), *b = ir_vec_strip_int(r->m.rhs);
        if (a->kind == ND_VAR && a->m.var == lv->m.var)
          return ir_vec_reduce_add(P, lv->m.var, r->m.rhs, r->kind == ND_SUB);
        if (r->kind == ND_ADD && b->kind == ND_VAR && b->m.var == lv->m.var)
          return ir_vec_reduce_add(P, lv->m.var, r->m.lhs, false);
      }
    }
    return ir_vec_assign(P, lv, ir_vec_rhs(P, lv, e->m.rhs));
  }
  case ND_ARITH_ASSIGN: {
    Node *lv = e->m.lhs;
    VecClass cls = ir_vec_class(lv->ty);
    if (!cls)
      return false;
    if (ir_vec_red_var(P, lv)) {            // s += x、s -= x
      if (e->arith_kind != ND_ADD && e->arith_kind != ND_SUB)
        return false;
      return ir_vec_reduce_add(P, lv->m.var, e->m.rhs, e->arith_kind == ND_SUB);
    }
    VecVal cur = ir_vec_rhs(P, lv, lv);
    if (cur.node < 0)
      return false;
    // ir_update と同じ式を作る
    Node *null = ir_alloc(sizeof(Node)), *x = ir_alloc(sizeof(Node));
    *null = (Node){.kind = ND_NULL_EXPR, .ty = lv->ty, .tok = e->m.rhs->tok};
    *x = (Node){.kind = e->arith_kind, .m.lhs = null, .m.rhs = e->m.rhs, .tok = e->m.rhs->tok};
    add_type(x);
    P->cur = cur;
    VecVal v = ir_vec_rhs(P, lv, new_cast(x, lv->ty));
    P->cur.node = -1;
    return ir_vec_assign(P, lv, v);
  }
  default:
    return false;
  }
}

// 文 t が代入 1 つなら、それ
static Node *ir_vec_one_assign(Node *t) {
  while (t && t->kind == ND_BLOCK && t->blk.body && !t->blk.body->next && !t->blk.local_labels && !t->dfr_from)
    t = t->blk.body;
  if (!t || t->kind != ND_EXPR_STMT || t->dfr_from || t->dfr_dest)
    return NULL;
  t = ir_vec_strip_void(t->m.lhs);
  return t && t->kind == ND_ASSIGN && !t->dfr_from && !t->dfr_dest ? t : NULL;
}

static bool ir_vec_if(VecPlan *P, Node *s) {
  Node *c = s->ctrl.cond, *t = ir_vec_one_assign(s->ctrl.then), *f = ir_vec_one_assign(s->ctrl.els);
  // if (x > m) m = x;
  if (t && !s->ctrl.els && P->mask < 0 && ir_vec_red_var(P, t->m.lhs) &&
      ir_vec_reduce_minmax(P, t->m.lhs, c, t->m.rhs, t->m.lhs))
    return true;
  // if (c) p[i] = x; else p[i] = y; は p[i] = c ? x : y（どちらでも書く）
  if (t && f && ir_vec_same_expr(t->m.lhs, f->m.lhs) && t->m.rhs->ty->kind == f->m.rhs->ty->kind) {
    Node *sel = ir_alloc(sizeof(Node)), *as = ir_alloc(sizeof(Node));
    *sel = (Node){.kind = ND_COND, .ty = t->m.rhs->ty, .tok = s->tok};
    sel->ctrl.cond = c;
    sel->ctrl.then = t->m.rhs;
    sel->ctrl.els = f->m.rhs;
    *as = *t;
    as->m.rhs = sel;
    return ir_vec_effect(P, as);
  }
  int m = ir_vec_mask(P, c, 0), old = P->mask;
  if (m < 0)
    return false;
  bool ok = true;
  for (int k = 0; k < 2 && ok; k++) {
    Node *b = k ? s->ctrl.els : s->ctrl.then;
    if (!b)
      continue;
    int x = k ? ir_vec_op(P, VC_INT, P->nodes[m].w, VO_NOT, m, -1, -1) : m;
    if (x >= 0 && old >= 0) {
      int w = MIN(P->nodes[x].w, P->nodes[old].w);
      int y = ir_vec_conv(P, old, w, true);
      x = y < 0 ? -1 : ir_vec_conv(P, x, w, true);
      x = x < 0 ? -1 : ir_vec_op(P, VC_INT, w, VO_AND, x, y, -1);
    }
    P->mask = x;
    ok = x >= 0 && ir_vec_stmt(P, b);
    P->mask = old;
  }
  return ok;
}

bool ir_vec_stmt(VecPlan *P, Node *s) {
  if (s->dfr_from || s->dfr_dest)
    return false;
  switch (s->kind) {
  case ND_NULL_STMT:
    return true;
  case ND_BLOCK:
    if (s->blk.local_labels)
      return false;
    for (Node *n = s->blk.body; n; n = n->next)
      if (!ir_vec_stmt(P, n))
        return false;
    return true;
  case ND_EXPR_STMT:
    return ir_vec_effect(P, s->m.lhs);
  case ND_IF:
    return ir_vec_if(P, s);
  case ND_FOR:
    return ir_vec_inner_loop(P, s);
  default:
    return false;
  }
}

// 本体が書き換える変数を集める。扱わない形があれば false（たいていのループはここで終わる）
bool ir_vec_find_written(VecPlan *P, Node *n, int depth) {
  n = ir_vec_strip_void(n);
  if (!n || depth > 16)
    return false;
  switch (n->kind) {
  case ND_NULL_STMT: case ND_NULL_EXPR:
    return true;
  case ND_BLOCK:
    for (Node *c = n->blk.body; c; c = c->next)
      if (!ir_vec_find_written(P, c, depth + 1))
        return false;
    return true;
  case ND_EXPR_STMT:
    return ir_vec_find_written(P, n->m.lhs, depth + 1);
  case ND_IF:
    return ir_vec_find_written(P, n->ctrl.then, depth + 1) &&
           (!n->ctrl.els || ir_vec_find_written(P, n->ctrl.els, depth + 1));
  case ND_FOR:      // 内側のループ（数える変数は ir_vec_inner_loop が調べる）
    return !P->kfree && n->ctrl.then && ir_vec_find_written(P, n->ctrl.then, depth + 1);
  case ND_COMMA: case ND_CHAIN:
    return ir_vec_find_written(P, n->m.lhs, depth + 1) && ir_vec_find_written(P, n->m.rhs, depth + 1);
  case ND_ASSIGN: case ND_ARITH_ASSIGN: {
    Node *lv = n->m.lhs;
    if (lv->kind != ND_VAR)
      return lv->kind == ND_DEREF || lv->kind == ND_MEMBER;
    if (!ir_is_ssa_node(lv) || lv->m.var == P->var || P->nwritten == VEC_MAX_WRITTEN)
      return false;
    P->written[P->nwritten++] = lv->m.var;
    return true;
  }
  default:
    return false;
  }
}

// 1 回に要素 2〜4 個分進む仲間を調べる（VecGroup）。どれも m 個の並びの中にあり、書くならすべてに 1 回ずつ、書いた後では
// 読まない（読むのは最初の読み出しの所、書くのは最後の書き込みの所にまとめるため）
static bool ir_vec_check_strided(VecPlan *P, int g) {
  VecGroup *G = &P->groups[g];
  int64_t lo = INT64_MAX, hi = INT64_MIN;
  int used = 0, stored = 0;
  for (int i = 0; i < P->nrefs; i++)
    if (P->refs[i].group == g) {
      lo = MIN(lo, P->refs[i].off);
      hi = MAX(hi, P->refs[i].off);
    }
  if (hi - lo + G->size > G->lin.c)
    return false;
  for (int i = 0; i < P->nrefs; i++) {
    VecRef *r = &P->refs[i];
    if (r->group != g)
      continue;
    if ((r->off - lo) % G->size)
      return false;
    int bit = 1 << (r->off - lo) / G->size;
    if (stored & bit)
      return false;
    used |= bit;
    if (r->store) {
      stored |= bit;
      G->nstore++;
    }
  }
  if (stored && G->nstore != G->m)
    return false;
  G->lo = lo;
  if (!(used >> (G->m - 1)))
    P->tail = 1;
  return true;
}

bool ir_vec_plan(VecPlan *P, Node *body) {
  P->cur.node = P->mask = -1;
  if (!body || !ir_vec_find_written(P, body, 0) || !ir_vec_stmt(P, body) || !P->ngroups)
    return false;
  // 条件付きの読み出しは、同じ場所を必ず読み書きしているものだけ（ほかは、読めない番地かもしれない）
  for (int i = 0; i < P->nrefs; i++) {
    bool ok = !P->refs[i].cond;
    for (int j = 0; j < P->nrefs && !ok; j++)
      ok = !P->refs[j].cond && P->refs[j].group == P->refs[i].group && P->refs[j].off == P->refs[i].off;
    if (!ok)
      return false;
  }
  // 本体の外で宣言された変数の終わった後の値は、スカラーのループの最後の 1 回が決める
  for (int i = 0; i < P->nwritten; i++)
    if (!ir_vec_is_red(P, P->written[i]) && (!P->written[i]->loop || (P->written[i]->loop != P->outer && P->written[i]->loop != P->inner)))
      P->tail = 1;
  for (int g = 0; g < P->ngroups; g++)
    if (P->groups[g].m > 1 && !ir_vec_check_strided(P, g))
      return false;
  bool out = P->nreds > 0;
  for (int i = 0; i < P->nrefs; i++)
    out |= P->refs[i].store;
  if (!out)
    return false;
  // 1 回に進む要素の数: いちばん狭いレーンのベクトルが 1 本以上、いちばん広いレーンのベクトルが 2 本以上
  // （A53 の浮動小数点の待ちを埋める）。double はほかの幅と混ぜない
  int lo = 16, hi = 0;
  for (int i = 0; i < P->nnodes; i++) {
    lo = MIN(lo, P->nodes[i].w);
    hi = MAX(hi, P->nodes[i].w);
  }
  if (hi == 8 && lo != 8)
    return false;
  P->block = MAX(VEC_BYTES / lo, 2 * VEC_BYTES / hi);
  return true;
}
