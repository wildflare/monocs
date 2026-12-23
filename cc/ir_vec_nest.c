// 中間表現: 外側のループのベクトル化（2026-12-23）
//
//   for (j...) { s = 0; for (k...) s += a[i][k] * b[k][j]; c[i][j] = s; }
//
// のように、本体に数えるループを 1 つ含むループを、外側（j）の何要素かをまとめて進める。内側のループはそのまま回り、
// 1 要素ごとに見れば足す順番は変わらないので、浮動小数点の合計でも答えは同じ。内側のループの変数を K とする。
//
// - 内側のループの回り方（始め・終わり）は、外側の V によらないこと。1 回は回ることを先に確かめる（do-while にし、
//   変わらない読み出しを前に出せるように）。
// - 番地が K で変わる読み出し（b[k][j]。inner の仲間）と、K だけで変わる値（a[i][k]。VN_UNI）は、その場で番地を計算する。
//   番地は K の 1 次式だけ（ir_vec_affine）なので、K の始めと終わりの番地の間に全部入る。それが書き込みの範囲と
//   重ならないことを、ループの前に調べる。
// - 内側のループをまたぐ変数（s）は、始めと 1 回の終わりに VS_SETLV で入れ、VN_LV で読む。

#include "ir_vec_int.h"

// 式 e に K が出てくるか（ir_vec_invariant・ir_vec_lin が通す形だけ）
bool ir_vec_uses_k(VecPlan *P, Node *e) {
  switch (e->kind) {
  case ND_NUM:
    return false;
  case ND_VAR:
    return e->m.var == P->k;
  case ND_CAST: case ND_POS: case ND_NEG: case ND_BITNOT: case ND_DEREF: case ND_MEMBER: case ND_ADDR:
    return ir_vec_uses_k(P, e->m.lhs);
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
    return ir_vec_uses_k(P, e->m.lhs) || ir_vec_uses_k(P, e->m.rhs);
  default:
    return true;
  }
}

// 番地・整数の式 e（場所なら、その番地）が K の 1 次式か。回り込む計算（符号なしの 32 ビット）は除く
bool ir_vec_affine(VecPlan *P, Node *e, int depth) {
  if (depth > 16)
    return false;
  if (e->kind == ND_VAR && e->m.var == P->k)
    return true;
  bool place = depth == 0 || e->ty->kind == TY_ARRAY;     // 最初は読む場所。配列の「値」は番地
  if (e->kind == ND_MEMBER && place)
    return ir_vec_affine(P, e->m.lhs, 0);
  if (e->kind == ND_DEREF && place)
    return ir_vec_affine(P, e->m.lhs, depth + 1);
  if (!ir_vec_uses_k(P, e))
    return true;
  Type *ty = e->ty;
  bool wraps = is_integer(ty) && ty->size < 8 && !ir_is_signed(ty);
  switch (e->kind) {
  case ND_ADDR:
    return ir_vec_affine(P, e->m.lhs, 0);
  case ND_CAST: {
    Node *x = e->m.lhs;
    Type *from = x->ty;
    if (from->kind == TY_ARRAY)
      return ir_vec_affine(P, x, depth + 1);
    if ((!is_integer(from) && from->kind != TY_PTR) || (!is_integer(ty) && ty->kind != TY_PTR) || ty->kind == TY_BOOL ||
        ty->size < from->size || (ty->size == from->size && ty->size < 8 && ir_is_signed(ty) != ir_is_signed(from)))
      return false;
    if (ty->size > from->size && !ir_is_signed(from) && x->kind != ND_VAR)
      return false;
    return ir_vec_affine(P, x, depth + 1);
  }
  case ND_ADD: case ND_SUB:
    return !wraps && ir_vec_affine(P, e->m.lhs, depth + 1) && ir_vec_affine(P, e->m.rhs, depth + 1);
  case ND_MUL:
    if (wraps || (ir_vec_uses_k(P, e->m.lhs) && ir_vec_uses_k(P, e->m.rhs)))
      return false;
    return ir_vec_affine(P, e->m.lhs, depth + 1) && ir_vec_affine(P, e->m.rhs, depth + 1);
  default:
    return false;
  }
}

static bool ir_vec_step(VecPlan *P, VecStepKind kind, int node, int ref) {
  if (P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return false;
  P->steps[P->nsteps++] = (VecStep){kind, node, ref, -1, false};
  return true;
}

// 内側のループをまたぐ変数 i に、今の値を入れる（整数は変数の型の幅で）
static bool ir_vec_set_lv(VecPlan *P, int i) {
  int t = ir_vec_find_tmp(P, P->lv[i].var);
  if (t < 0)
    return false;
  int v = ir_vec_class(P->lv[i].var->ty) == VC_INT ? ir_vec_use(P, P->tmp[t].v, P->lv[i].w) : P->tmp[t].v.node;
  return v >= 0 && ir_vec_step(P, VS_SETLV, v, i);
}

static bool ir_vec_get_lv(VecPlan *P, int i) {
  Type *ty = P->lv[i].var->ty;
  int v = ir_vec_leaf(P, VN_LV, ir_vec_class(ty), P->lv[i].w);
  if (v < 0)
    return false;
  P->nodes[v].ref = i;
  P->tmp[ir_vec_find_tmp(P, P->lv[i].var)].v = (VecVal){v, ir_vec_class(ty) == VC_INT ? ir_vec_type_range(ty) : (VecRange){0}};
  return true;
}

// for (K = 始め; K < E; K++) の始めの代入
static bool ir_vec_inner_init(VecPlan *P, Node *s) {
  if (!s || s->kind != ND_EXPR_STMT || s->dfr_from || s->dfr_dest)
    return false;
  Node *e = ir_vec_strip_void(s->m.lhs);
  while (e && (e->kind == ND_CHAIN || e->kind == ND_COMMA) && !e->dfr_from && !e->dfr_dest) {
    if (e->m.rhs->kind == ND_NULL_EXPR)
      e = ir_vec_strip_void(e->m.lhs);
    else if (e->m.lhs->kind == ND_NULL_EXPR)
      e = ir_vec_strip_void(e->m.rhs);
    else
      return false;
  }
  return e && e->kind == ND_ASSIGN && !e->dfr_from && !e->dfr_dest && e->m.lhs->kind == ND_VAR && e->m.lhs->m.var == P->k &&
         ir_vec_invariant(P, e->m.rhs, 0);
}

// 本体の中のループ s を計画に入れる
bool ir_vec_inner_loop(VecPlan *P, Node *s) {
  Obj *k;
  int64_t step;
  if (P->inner || P->mask >= 0 || !s->ctrl.cond || !s->ctrl.for_inc || !s->ctrl.then ||
      !ir_loop_step(s->ctrl.for_inc, &k, &step) || step != 1 || k == P->var || (k->ty->size != 4 && k->ty->size != 8) ||
      k->ty->kind == TY_BITINT || ir_vec_find_tmp(P, k) >= 0)
    return false;
  for (int i = 0; i < P->nwritten; i++)
    if (P->written[i] == k)
      return false;     // 本体が K を書き換える
  P->inner = s;
  P->k = k;
  // 条件 K < E。E も始めも、V と本体が書き換える変数によらない
  Obj *v = P->var;
  if (!ir_vec_inner_init(P, s->ctrl.for_init))
    return false;
  P->var = k;
  P->k = v;
  bool ok = ir_vec_cond(P, s->ctrl.cond, &P->kcond);
  P->var = v;
  P->k = k;
  if (!ok)
    return false;
  // 前に代入してあって、内側の本体が書き換える変数
  VecPlan *Q = ir_alloc(sizeof(VecPlan));
  Q->var = k;
  if (!ir_vec_find_written(Q, s->ctrl.then, 0))
    return false;
  for (int i = 0; i < Q->nwritten; i++) {
    Obj *var = Q->written[i];
    bool dup = ir_vec_find_tmp(P, var) < 0;
    for (int j = 0; j < P->nlv; j++)
      dup |= P->lv[j].var == var;
    if (dup)
      continue;
    if (P->nlv == VEC_MAX_LV)
      return false;
    P->lv[P->nlv].var = var;
    P->lv[P->nlv++].w = var->ty->size;
    if (!ir_vec_set_lv(P, P->nlv - 1))
      return false;
  }
  if (!ir_vec_step(P, VS_BEGIN, 0, -1))
    return false;
  for (int i = 0; i < P->nlv; i++)
    if (!ir_vec_get_lv(P, i))
      return false;
  int ntmp = P->ntmp;
  P->kfree = true;
  ok = ir_vec_stmt(P, s->ctrl.then);
  P->kfree = false;
  if (!ok)
    return false;
  for (int i = 0; i < P->nlv; i++)
    if (!ir_vec_set_lv(P, i))
      return false;
  if (!ir_vec_step(P, VS_END, 0, -1))
    return false;
  P->ntmp = ntmp;     // 内側の本体の中だけの変数は、ここで終わり（後で読めば断る）
  for (int i = 0; i < P->nlv; i++)
    if (!ir_vec_get_lv(P, i))
      return false;
  return true;
}

// 内側のループは同じ文を何度も通るので、書き込みのある仲間は、いつも同じ場所だけ（回をまたいで順が変わらないように）
bool ir_vec_nest_static_ok(VecPlan *P) {
  if (!P->inner)
    return true;
  bool any = false;
  for (int g = 0; g < P->ngroups; g++) {
    int64_t lo, hi;
    bool store;
    any |= !P->groups[g].inner;
    ir_vec_extent(P, g, &lo, &hi, &store);
    if (store && P->groups[g].m == 1 && lo != hi)
      return false;
  }
  return any;     // 進み具合を数える番地が要る
}

static IrInst *ir_vec_min(IrInst *a, IrInst *b, int cond) {
  IrInst *c = ir_bin(IR_CMP, a, b);
  c->cond = cond;
  IrInst *s = ir_new(IR_SELECT);
  s->a = c;
  s->b = a;
  s->c = b;
  return ir_emit(s);
}

static void ir_vec_set_k(VecPlan *P, IrInst *v) { ir_write_var(P->k, ir_cur, v); }

// 内側のループが 1 回は回るか（0 回なら読まないはずのものを、番地の計算で読まないように、最初に調べる）
void ir_vec_check_trips(VecPlan *P, IrBlock *no) {
  if (!P->inner)
    return;
  ir_stmt(P->inner->ctrl.for_init);
  IrBlock *ok = ir_new_block();
  ir_cond(P->inner->ctrl.cond, ok, no);
  ir_seal(ok);
  ir_cur = ok;
}

// 番地が K で変わる読み出しの範囲と、書き込みの範囲が離れているか。n は外側の回数、K は始めの値になっている
void ir_vec_check_nest(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no) {
  if (!P->inner)
    return;
  Node *lv[VEC_MAX_REFS + VEC_MAX_INVLOADS];
  int group[VEC_MAX_REFS + VEC_MAX_INVLOADS], cnt = 0;
  for (int i = 0; i < P->nrefs; i++)
    if (P->groups[P->refs[i].group].inner) {
      lv[cnt] = P->refs[i].lv;
      group[cnt++] = P->refs[i].group;
    }
  for (int i = 0; i < P->nuniload; i++) {
    lv[cnt] = P->uniload[i];
    group[cnt++] = -1;
  }
  if (!cnt)
    return;
  IrInst *first[VEC_MAX_REFS + VEC_MAX_INVLOADS];
  for (int i = 0; i < cnt; i++)
    first[i] = ir_addr(lv[i]);
  IrInst *e = ir_cast(ir_expr(P->kcond.bound), P->kcond.bound->ty, P->k->ty);
  if (!P->kcond.incl)
    e = ir_normalize(ir_bin(IR_SUB, e, ir_const(1)), P->k->ty);
  ir_vec_set_k(P, e);
  for (int i = 0; i < cnt; i++) {
    IrInst *last = ir_addr(lv[i]);
    IrInst *lo = ir_vec_min(first[i], last, CC_LO), *hi = ir_vec_min(first[i], last, CC_HI);
    int64_t size = lv[i]->ty->size;
    hi = group[i] < 0 ? ir_vec_offset(hi, size) : ir_bin(IR_ADD, hi, ir_bin(IR_MUL, n, ir_const(P->groups[group[i]].lin.c)));
    for (int g = 0; g < P->ngroups; g++) {
      int64_t slo, shi;
      bool store;
      ir_vec_extent(P, g, &slo, &shi, &store);
      VecLin l;
      P->kfree = true;
      bool apart = !store || (ir_vec_lin_addr(P, lv[i], &l) && ir_vec_distinct(&l, &P->groups[g].lin));
      P->kfree = false;
      if (apart)
        continue;
      // hi <= 書き込みの始め か、書き込みの終わり <= lo
      IrInst *c = ir_bin(IR_CMP, hi, ir_vec_offset(base[g], slo));
      c->cond = CC_LS;
      IrBlock *next = ir_new_block(), *other = ir_new_block();
      ir_branch(c, next, other);
      ir_seal(other);
      ir_cur = other;
      c = ir_bin(IR_CMP, ir_bin(IR_ADD, ir_vec_offset(base[g], shi), ir_bin(IR_MUL, n, ir_const(P->groups[g].lin.c))), lo);
      c->cond = CC_LS;
      ir_branch(c, next, no);
      ir_seal(next);
      ir_cur = next;
    }
  }
}
