// 中間表現: ループのベクトル化の計画（本体の文を調べて、計算の節と読み書きの並びにする）

#include "ir_vec_int.h"

// 扱う要素の型（4 バイトの整数、float、double）
VecClass ir_vec_class(Type *ty) {
  if (!ty || (ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    return VC_NONE;
  if (ty->kind == TY_FLOAT)
    return VC_F32;
  if (ty->kind == TY_DOUBLE)
    return VC_F64;
  if (is_integer(ty) && ty->size == 4 && ty->kind != TY_BITINT && ty->kind != TY_BOOL)
    return VC_I32;
  return VC_NONE;
}

static int ir_vec_esz(VecClass c) { return c == VC_F64 ? 8 : 4; }

static int ir_vec_new_node(VecPlan *P, VecNode n) {
  if (P->nnodes == VEC_MAX_NODES || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return -1;
  int *in[3] = {&n.a, &n.b, &n.c};
  for (int i = 0; i < 3 && n.kind == VN_OP; i++)
    if (*in[i] >= 0)
      P->nodes[*in[i]].uses++;
  P->nodes[P->nnodes] = n;
  P->steps[P->nsteps++] = (VecStep){P->nnodes, -1};
  return P->nnodes++;
}

static int ir_vec_op(VecPlan *P, VecClass cls, int op, int a, int b, int c) {
  return ir_vec_new_node(P, (VecNode){.kind = VN_OP, .cls = cls, .op = op, .a = a, .b = b, .c = c});
}

// 読み書きを 1 つ足す。番地が「1 回ごとに要素 1 つ進む」形でなければ -1
static int ir_vec_new_ref(VecPlan *P, Node *lv, bool store) {
  VecClass cls = ir_vec_class(lv->ty);
  if (!cls || (P->esz && ir_vec_esz(cls) != P->esz) || P->nrefs == VEC_MAX_REFS)
    return -1;
  P->esz = ir_vec_esz(cls);
  VecLin l;
  if (!ir_vec_lin_addr(P, lv, &l) || l.c != P->esz)
    return -1;
  int g = 0;
  while (g < P->ngroups && !ir_vec_same_terms(&P->groups[g].lin, &l))
    g++;
  if (g == P->ngroups) {
    if (g == VEC_MAX_GROUPS)
      return -1;
    P->groups[P->ngroups++] = (VecGroup){l, lv};
  }
  int64_t off = l.k - P->groups[g].lin.k;
  if (off % P->esz || off > 4096 || off < -4096)
    return -1;
  P->refs[P->nrefs] = (VecRef){.lv = lv, .store = store, .cls = cls, .group = g, .off = off};
  return P->nrefs++;
}

static int ir_vec_load(VecPlan *P, Node *lv) {
  int r = ir_vec_new_ref(P, lv, false);
  if (r < 0)
    return -1;
  return ir_vec_new_node(P, (VecNode){.kind = VN_LOAD, .cls = P->refs[r].cls, .ref = r, .a = -1, .b = -1, .c = -1});
}

static int ir_vec_expr(VecPlan *P, Node *e, int depth);

// 1 つの式の中の a*b + c（スカラーの計算と同じところで、同じようにまとめる。丸めの回数が変わると答えが変わるため）
static int ir_vec_contract(VecPlan *P, Node *e, VecClass cls, bool *matched, int depth) {
  IrOp op;
  Node *n[3];
  *matched = ir_fp_contract_match(e, &op, n);
  if (!*matched)
    return -1;
  int a = ir_vec_expr(P, n[0], depth + 1);
  int b = a < 0 ? -1 : ir_vec_expr(P, n[1], depth + 1);
  int c = b < 0 ? -1 : ir_vec_expr(P, n[2], depth + 1);
  if (c < 0)
    return -1;
  if (op == IR_FNMSUB) {      // a*b - c = a*b + (-c)
    c = ir_vec_op(P, cls, VO_FNEG, c, -1, -1);
    if (c < 0)
      return -1;
  }
  return ir_vec_op(P, cls, op == IR_FMSUB ? VO_FMLS : VO_FMLA, a, b, c);
}

static int ir_vec_binary(VecPlan *P, Node *e, VecClass cls, int depth) {
  bool matched = false;
  if (cls != VC_I32) {
    int v = ir_vec_contract(P, e, cls, &matched, depth);
    if (matched)
      return v;
  }
  int op;
  bool fp = cls != VC_I32;
  switch (e->kind) {
  case ND_ADD: op = fp ? VO_FADD : VO_ADD; break;
  case ND_SUB: op = fp ? VO_FSUB : VO_SUB; break;
  case ND_MUL: op = fp ? VO_FMUL : VO_MUL; break;
  case ND_BITAND: op = VO_AND; break;
  case ND_BITOR: op = VO_OR; break;
  case ND_BITXOR: op = VO_XOR; break;
  default: return -1;
  }
  int a = ir_vec_expr(P, e->m.lhs, depth + 1);
  int b = a < 0 ? -1 : ir_vec_expr(P, e->m.rhs, depth + 1);
  if (b < 0)
    return -1;
  // 整数の a*b + c、c - a*b は 1 命令に（ほかで使わない掛け算だけ。元の掛け算の節は使われなくなり、ir_dce が消す）
  if (op == VO_ADD || op == VO_SUB)
    for (int k = 0; k < 2; k++) {
      int m = k ? a : b, o = k ? b : a;
      VecNode *x = &P->nodes[m];
      if (x->kind == VN_OP && x->op == VO_MUL && !x->uses && m != o && (op == VO_ADD || !k))
        return ir_vec_op(P, cls, op == VO_ADD ? VO_MLA : VO_MLS, x->a, x->b, o);
    }
  return ir_vec_op(P, cls, op, a, b, -1);
}

// 式を節にする。扱えなければ -1
static int ir_vec_expr(VecPlan *P, Node *e, int depth) {
  if (!e || depth > 16 || e->dfr_from || e->dfr_dest)
    return -1;
  if (e->kind == ND_NULL_EXPR)
    return P->cur;
  VecClass cls = ir_vec_class(e->ty);
  if (!cls || (P->esz && ir_vec_esz(cls) != P->esz))
    return -1;
  if (ir_vec_invariant(P, e, 0))
    return ir_vec_new_node(P, (VecNode){.kind = VN_INV, .cls = cls, .inv = e, .a = -1, .b = -1, .c = -1});
  switch (e->kind) {
  case ND_VAR:
    if (ir_is_ssa_node(e)) {
      for (int i = 0; i < P->ntmp; i++)
        if (P->tmp[i] == e->m.var)
          return P->tmpval[i];
      return -1;    // V そのもの、前の回の値を使う変数（合計など）
    }
    return -1;
  case ND_DEREF:
  case ND_MEMBER:
    return ir_vec_load(P, e);
  case ND_POS:
    return ir_vec_expr(P, e->m.lhs, depth + 1);
  case ND_CAST:     // 同じ種類の中（int と unsigned など）だけ
    if (ir_vec_class(e->m.lhs->ty) != cls)
      return -1;
    return ir_vec_expr(P, e->m.lhs, depth + 1);
  case ND_NEG:
  case ND_BITNOT: {
    int a = ir_vec_expr(P, e->m.lhs, depth + 1);
    if (a < 0)
      return -1;
    return ir_vec_op(P, cls, e->kind == ND_BITNOT ? VO_NOT : cls == VC_I32 ? VO_NEG : VO_FNEG, a, -1, -1);
  }
  default:
    return ir_vec_binary(P, e, cls, depth);
  }
}

// 値を左辺に入れる
static bool ir_vec_assign(VecPlan *P, Node *lv, int v) {
  if (v < 0)
    return false;
  if (lv->kind == ND_VAR && ir_is_ssa_node(lv)) {
    int i = 0;
    while (i < P->ntmp && P->tmp[i] != lv->m.var)
      i++;
    if (i == P->ntmp) {
      if (i == VEC_MAX_WRITTEN)
        return false;
      P->tmp[P->ntmp++] = lv->m.var;
    }
    P->tmpval[i] = v;
    return true;
  }
  if (lv->kind != ND_DEREF && lv->kind != ND_MEMBER)
    return false;
  int r = ir_vec_new_ref(P, lv, true);
  if (r < 0 || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return false;
  P->steps[P->nsteps++] = (VecStep){v, r};
  return true;
}

static bool ir_vec_effect(VecPlan *P, Node *e) {
  while (e && e->kind == ND_CAST && e->ty->kind == TY_VOID)
    e = e->m.lhs;
  if (!e || e->dfr_from || e->dfr_dest)
    return false;
  switch (e->kind) {
  case ND_NULL_EXPR:
    return true;
  case ND_COMMA:
  case ND_CHAIN:
    return ir_vec_effect(P, e->m.lhs) && ir_vec_effect(P, e->m.rhs);
  case ND_ASSIGN: {
    VecClass cls = ir_vec_class(e->m.lhs->ty);
    if (!cls || cls != ir_vec_class(e->m.rhs->ty))
      return false;
    return ir_vec_assign(P, e->m.lhs, ir_vec_expr(P, e->m.rhs, 0));
  }
  case ND_ARITH_ASSIGN: {
    Node *lv = e->m.lhs;
    if (!ir_vec_class(lv->ty))
      return false;
    int cur = ir_vec_expr(P, lv, 0);
    if (cur < 0)
      return false;
    // ir_update と同じ式を作る
    Node *null = ir_alloc(sizeof(Node)), *x = ir_alloc(sizeof(Node));
    *null = (Node){.kind = ND_NULL_EXPR, .ty = lv->ty, .tok = e->m.rhs->tok};
    *x = (Node){.kind = e->arith_kind, .m.lhs = null, .m.rhs = e->m.rhs, .tok = e->m.rhs->tok};
    add_type(x);
    P->cur = cur;
    int v = ir_vec_expr(P, new_cast(x, lv->ty), 0);
    P->cur = -1;
    return ir_vec_assign(P, lv, v);
  }
  default:
    return false;
  }
}

static bool ir_vec_stmt(VecPlan *P, Node *s) {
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
  default:
    return false;
  }
}

// 本体が書き換える変数を集める。扱わない形があれば false（たいていのループはここで終わる）
static bool ir_vec_find_written(VecPlan *P, Node *n, int depth) {
  while (n && n->kind == ND_CAST && n->ty->kind == TY_VOID)
    n = n->m.lhs;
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

bool ir_vec_plan(VecPlan *P, Node *body) {
  P->cur = -1;
  if (!body || !ir_vec_find_written(P, body, 0) || !ir_vec_stmt(P, body))
    return false;
  bool store = false;
  for (int i = 0; i < P->nrefs; i++)
    store |= P->refs[i].store;
  return store;
}
