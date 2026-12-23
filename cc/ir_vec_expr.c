// 中間表現: ループのベクトル化の、式を計算の節にするところ
//
// 整数は、レーン（ベクトルの中の 1 要素分）の幅 w（1・2・4 バイト）を選んで計算する。C では char・short の計算は int に
// 広げてするが、+ - * & | ^ ~ と左シフトの結果の下 w バイトは、入力の下 w バイトだけで決まるので、書き込む幅のまま計算
// してよい。右シフト・最大・最小・割り算・広げる変換は、値そのものが要るので、値の範囲（VecRange）が収まる幅で計算して
// から狭める。

#include "ir_vec_int.h"

//
// 節
//
static int ir_vec_new_node(VecPlan *P, VecNode n) {
  if (P->nnodes == VEC_MAX_NODES || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return -1;
  int *in[3] = {&n.a, &n.b, &n.c};
  for (int i = 0; i < 3 && n.kind == VN_OP; i++)
    if (*in[i] >= 0)
      P->nodes[*in[i]].uses++;
  if (n.kind == VN_OP)
    n.pair = P->nodes[n.a].pair + (n.op == VO_UADDLP || n.op == VO_SADDLP);
  P->nodes[P->nnodes] = n;
  P->steps[P->nsteps++] = (VecStep){VS_CALC, P->nnodes, -1, -1, false};
  return P->nnodes++;
}

int ir_vec_op(VecPlan *P, VecClass cls, int w, int op, int a, int b, int c) {
  if (a < 0)
    return -1;
  return ir_vec_new_node(P, (VecNode){.kind = VN_OP, .cls = cls, .w = w, .op = op, .a = a, .b = b, .c = c});
}

static int ir_vec_shift(VecPlan *P, int w, int op, int a, int sh) {
  int v = ir_vec_op(P, VC_INT, w, op, a, -1, -1);
  if (v >= 0)
    P->nodes[v].sh = sh;
  return v;
}

int ir_vec_leaf(VecPlan *P, VecNodeKind kind, VecClass cls, int w) {
  return ir_vec_new_node(P, (VecNode){.kind = kind, .cls = cls, .w = w, .a = -1, .b = -1, .c = -1});
}

// 整数の節 v のレーンを幅 w に（狭めるなら下だけ。広げるなら sign で）
int ir_vec_conv(VecPlan *P, int v, int w, bool sign) {
  while (v >= 0 && P->nodes[v].w < w)
    v = ir_vec_op(P, VC_INT, P->nodes[v].w * 2, sign ? VO_SXTL : VO_UXTL, v, -1, -1);
  while (v >= 0 && P->nodes[v].w > w) {
    VecNode *x = &P->nodes[v];
    if (x->kind == VN_OP && (x->op == VO_USHR || x->op == VO_SSHR) && !x->uses && x->sh <= x->w * 4)
      v = ir_vec_shift(P, x->w / 2, VO_SHRN, x->a, x->sh);    // ずらして狭める
    else
      v = ir_vec_op(P, VC_INT, x->w / 2, VO_XTN, v, -1, -1);
  }
  return v;
}

// 読み書きを 1 つ足す。番地が「1 回ごとに要素 1 つ進む」形でなければ -1
int ir_vec_new_ref(VecPlan *P, Node *lv, bool store) {
  VecClass cls = ir_vec_class(lv->ty);
  if (!cls || P->nrefs == VEC_MAX_REFS || ir_is_bitfield(lv))
    return -1;
  VecLin l;
  if (!ir_vec_lin_addr(P, lv, &l))
    return -1;
  l.c *= P->step;
  int size = lv->ty->size, m = l.c > 0 && l.c <= 4 * size && l.c % size == 0 ? (int)(l.c / size) : 0;
  if (!m)
    return -1;
  bool inner = P->kfree && ir_vec_uses_k(P, lv);
  if (inner ? store || m > 1 || !ir_vec_affine(P, lv, 0) : P->kfree && store && m > 1)
    return -1;
  int g = 0;
  while (g < P->ngroups && !ir_vec_same_terms(&P->groups[g].lin, &l))
    g++;
  if (g == P->ngroups) {
    if (g == VEC_MAX_GROUPS)
      return -1;
    P->groups[P->ngroups++] = (VecGroup){.lin = l, .lv = lv, .m = m, .size = size, .inner = inner};
  }
  if (P->groups[g].size != size)
    return -1;      // 大きさの違うメンバーの混ざった構造体
  int64_t off = l.k - P->groups[g].lin.k;
  if (off > 4096 || off < -4096)
    return -1;
  P->refs[P->nrefs] = (VecRef){.lv = lv, .store = store, .ty = lv->ty, .group = g, .off = off,
                                  .cond = P->incond || P->mask >= 0};
  return P->nrefs++;
}

static int ir_vec_load(VecPlan *P, Node *lv) {
  int r = ir_vec_new_ref(P, lv, false);
  if (r < 0)
    return -1;
  int v = ir_vec_leaf(P, VN_LOAD, ir_vec_class(lv->ty), lv->ty->size);
  if (v >= 0)
    P->nodes[v].ref = r;
  return v;
}

static int ir_vec_inv(VecPlan *P, Node *e, VecClass cls, int w) {
  int v = ir_vec_leaf(P, P->kfree && ir_vec_uses_k(P, e) ? VN_UNI : VN_INV, cls, w);
  if (v >= 0)
    P->nodes[v].inv = e;
  return v;
}

static int ir_vec_iv(VecPlan *P, int w) {
  P->uses_iv = true;
  return ir_vec_conv(P, ir_vec_leaf(P, VN_IV, VC_INT, 4), w, false);
}

//
// 整数の式
//
Node *ir_vec_strip_int(Node *n) {
  while (n->kind == ND_CAST && ir_vec_class(n->ty) == VC_INT && ir_vec_class(n->m.lhs->ty) == VC_INT &&
         (n->ty->size > n->m.lhs->ty->size ? ir_is_signed(n->ty) || !ir_is_signed(n->m.lhs->ty)
                                           : n->ty->size == n->m.lhs->ty->size && n->ty->size == 4))
    n = n->m.lhs;
  return n;
}

// (L op R) ? t : f が整数の最大・最小なら、その向きと 2 つの入力
bool ir_vec_minmax(Node *cond, Node *t, Node *f, bool *max, Node **l, Node **r) {
  int k = cond->kind;
  if (k != ND_LT && k != ND_LE && k != ND_GT && k != ND_GE)
    return false;
  if (ir_vec_class(cond->m.lhs->ty) != VC_INT || ir_vec_class(cond->m.rhs->ty) != VC_INT || !f ||
      ir_vec_class(t->ty) != VC_INT || ir_vec_class(f->ty) != VC_INT)
    return false;
  *max = k == ND_GT || k == ND_GE;
  *l = cond->m.lhs;     // 比べる型に変換したもの
  *r = cond->m.rhs;
  Node *x = ir_vec_strip_int(*l), *y = ir_vec_strip_int(*r);
  t = ir_vec_strip_int(t);
  f = ir_vec_strip_int(f);
  if (ir_vec_same_expr(t, y) && ir_vec_same_expr(f, x))
    *max = !*max;
  else if (!ir_vec_same_expr(t, x) || !ir_vec_same_expr(f, y))
    return false;
  return true;
}

// 値そのものを表せる、いちばん狭い幅（w 以上）。*sign はそのレーンを符号つきとして読むか。type は式の型
int ir_vec_exact(VecRange r, int w, bool type_signed, bool *sign) {
  for (; w < 4; w *= 2) {
    if (ir_vec_fits_u(r, w)) {
      *sign = false;
      return w;
    }
    if (ir_vec_fits_s(r, w)) {
      *sign = true;
      return w;
    }
  }
  *sign = type_signed;
  return 4;
}

static int ir_vec_int_minmax(VecPlan *P, Node *e, int w, int depth) {
  bool max, sign;
  Node *l, *r;
  if (!ir_vec_minmax(e->ctrl.cond, e->ctrl.then, e->ctrl.els, &max, &l, &r))
    return -1;
  VecRange a = ir_vec_range(P, l, 0), b = ir_vec_range(P, r, 0);
  int x = ir_vec_exact((VecRange){MIN(a.lo, b.lo), MAX(a.hi, b.hi)}, w, ir_is_signed(l->ty), &sign);
  int u = ir_vec_int(P, l, x, depth + 1);
  int v = u < 0 ? -1 : ir_vec_int(P, r, x, depth + 1);
  if (v < 0)
    return -1;
  return ir_vec_conv(P, ir_vec_op(P, VC_INT, x, max ? (sign ? VO_SMAX : VO_UMAX) : sign ? VO_SMIN : VO_UMIN, u, v, -1), w,
                     sign);
}

//
// 比較と選択
//

static int ir_vec_compare(VecPlan *P, Node *c, int depth) {
  Node *l = c->m.lhs, *r = c->m.rhs;
  VecClass cls = ir_vec_class(l->ty);
  bool eq = c->kind == ND_EQ || c->kind == ND_NE, strict = c->kind == ND_LT || c->kind == ND_GT, sign = true;
  if (!cls || cls != ir_vec_class(r->ty) || l->ty->size != r->ty->size)
    return -1;
  if (c->kind == ND_LT || c->kind == ND_LE) {     // > と >= だけにする
    Node *t = l;
    l = r;
    r = t;
  }
  int w = l->ty->size, op, a, b;
  if (cls == VC_INT) {
    VecRange x = ir_vec_range(P, l, 0), y = ir_vec_range(P, r, 0);
    w = ir_vec_exact((VecRange){MIN(x.lo, y.lo), MAX(x.hi, y.hi)}, 1, ir_is_signed(l->ty), &sign);
    a = ir_vec_int(P, l, w, depth + 1);
    b = a < 0 ? -1 : ir_vec_int(P, r, w, depth + 1);
    op = eq ? VO_CMEQ : strict ? (sign ? VO_CMGT : VO_CMHI) : sign ? VO_CMGE : VO_CMHS;
  } else {
    a = ir_vec_fp(P, l, depth + 1);
    b = a < 0 ? -1 : ir_vec_fp(P, r, depth + 1);
    op = eq ? VO_FCMEQ : strict ? VO_FCMGT : VO_FCMGE;
  }
  if (b < 0)
    return -1;
  a = ir_vec_op(P, VC_INT, w, op, a, b, -1);
  return c->kind == ND_NE ? ir_vec_op(P, VC_INT, w, VO_NOT, a, -1, -1) : a;
}

// 条件 c が成り立つレーンが全部 1 の節（レーンの幅は条件による。ir_vec_conv（符号つき）で変えられる）
int ir_vec_mask(VecPlan *P, Node *c, int depth) {
  if (!c || depth > 16 || c->dfr_from || c->dfr_dest)
    return -1;
  switch (c->kind) {
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
    return ir_vec_compare(P, c, depth + 1);
  case ND_NOT: {
    int m = ir_vec_mask(P, c->m.lhs, depth + 1);
    return m < 0 ? -1 : ir_vec_op(P, VC_INT, P->nodes[m].w, VO_NOT, m, -1, -1);
  }
  case ND_LOGAND:
  case ND_LOGOR: {
    int a = ir_vec_mask(P, c->m.lhs, depth + 1);
    P->incond++;
    int b = a < 0 ? -1 : ir_vec_mask(P, c->m.rhs, depth + 1);
    P->incond--;
    if (b < 0)
      return -1;
    int w = MIN(P->nodes[a].w, P->nodes[b].w);
    a = ir_vec_conv(P, a, w, true);
    b = a < 0 ? -1 : ir_vec_conv(P, b, w, true);
    return b < 0 ? -1 : ir_vec_op(P, VC_INT, w, c->kind == ND_LOGAND ? VO_AND : VO_OR, a, b, -1);
  }
  case ND_CAST:     // 真偽の変わらない変換
    if ((is_integer(c->ty) || c->ty->kind == TY_BOOL) && is_integer(c->m.lhs->ty) &&
        (c->ty->kind == TY_BOOL || c->ty->size >= c->m.lhs->ty->size))
      return ir_vec_mask(P, c->m.lhs, depth + 1);
    // fallthrough
  default: {        // 0 でないか
    if (ir_vec_class(c->ty) != VC_INT)
      return -1;
    bool sign;
    int w = ir_vec_exact(ir_vec_range(P, c, 0), 1, ir_is_signed(c->ty), &sign);
    int a = ir_vec_int(P, c, w, depth + 1);
    int z = a < 0 ? -1 : ir_vec_leaf(P, VN_ZERO, VC_INT, w);
    a = z < 0 ? -1 : ir_vec_op(P, VC_INT, w, VO_CMEQ, a, z, -1);
    return ir_vec_op(P, VC_INT, w, VO_NOT, a, -1, -1);
  }
  }
}

// マスク m のレーンで a、ほかで b（幅 w）
int ir_vec_bsl(VecPlan *P, VecClass cls, int w, int m, int a, int b) {
  if (m < 0 || a < 0 || b < 0)
    return -1;
  m = ir_vec_conv(P, m, w, true);
  return m < 0 ? -1 : ir_vec_op(P, cls, w, VO_BSL, a, b, m);
}

// c ? t : f（最大・最小でないもの）。腕は両方とも計算するので、条件付きの読み出しなどは後で調べる（VecRef の cond）
static int ir_vec_select(VecPlan *P, Node *e, VecClass cls, int w, int depth) {
  int m = ir_vec_mask(P, e->ctrl.cond, depth + 1);
  if (m < 0 || !e->ctrl.els)
    return -1;
  P->incond++;
  int a = cls == VC_INT ? ir_vec_int(P, e->ctrl.then, w, depth + 1) : ir_vec_fp(P, e->ctrl.then, depth + 1);
  int b = a < 0 ? -1 : cls == VC_INT ? ir_vec_int(P, e->ctrl.els, w, depth + 1) : ir_vec_fp(P, e->ctrl.els, depth + 1);
  P->incond--;
  return ir_vec_bsl(P, cls, w, m, a, b);
}

// 右シフト（負にならない値の、2 のべき乗での割り算も）
static int ir_vec_int_shr(VecPlan *P, Node *e, int k, int w, int depth) {
  bool sign;
  Node *x = e->m.lhs;
  VecRange r = ir_vec_range(P, x, 0);
  // (a + b) >> 1・(a + b + 1) >> 1 で、a・b がレーンに収まれば uhadd・urhadd
  if (k == 1 && w < 4 && x->kind == ND_ADD) {
    Node *a = x->m.lhs, *b = x->m.rhs;
    int64_t c;
    bool round = ir_vec_const_node(b, &c) && c == 1 && a->kind == ND_ADD;
    if (round) {
      b = a->m.rhs;
      a = a->m.lhs;
    }
    if (ir_vec_fits_u(ir_vec_range(P, a, 0), w) && ir_vec_fits_u(ir_vec_range(P, b, 0), w)) {
      int u = ir_vec_int(P, a, w, depth + 1);
      int v = u < 0 ? -1 : ir_vec_int(P, b, w, depth + 1);
      return v < 0 ? -1 : ir_vec_op(P, VC_INT, w, round ? VO_URHADD : VO_UHADD, u, v, -1);
    }
  }
  int xw = ir_vec_exact(r, w, ir_is_signed(x->ty), &sign), lw = w;
  // 結果の下 w バイトは、入力の下 k + 8w ビットで決まる（(x * a + y * (255 - a)) >> 8 を u8 に: 2 バイトで計算する）
  while (lw < 4 && k + w * 8 > lw * 8)
    lw *= 2;
  if (lw < xw && k + w * 8 <= lw * 8) {
    int a = ir_vec_int(P, x, lw, depth + 1);
    return ir_vec_conv(P, k ? ir_vec_shift(P, lw, VO_USHR, a, k) : a, w, false);
  }
  int a = ir_vec_int(P, x, xw, depth + 1);
  if (a < 0)
    return -1;
  if (k)
    a = ir_vec_shift(P, xw, sign ? VO_SSHR : VO_USHR, a, MIN(k, xw * 8 - (sign ? 1 : 0)));
  return ir_vec_conv(P, a, w, sign);
}

static int ir_vec_int_binary(VecPlan *P, Node *e, int w, int depth) {
  int op;
  int64_t k;
  switch (e->kind) {
  case ND_ADD: op = VO_ADD; break;
  case ND_SUB: op = VO_SUB; break;
  case ND_MUL: op = VO_MUL; break;
  case ND_BITAND: op = VO_AND; break;
  case ND_BITOR: op = VO_OR; break;
  case ND_BITXOR: op = VO_XOR; break;
  case ND_SHL:
    if (!ir_vec_const_node(e->m.rhs, &k) || k < 0 || k >= w * 8)
      return -1;
    return ir_vec_shift(P, w, VO_SHL, ir_vec_int(P, e->m.lhs, w, depth + 1), (int)k);
  case ND_SHR:
  case ND_SAR:
    if (!ir_vec_const_node(e->m.rhs, &k) || k < 0 || k > 31)
      return -1;
    return ir_vec_int_shr(P, e, (int)k, w, depth);
  case ND_DIV:
    if (!ir_vec_const_node(e->m.rhs, &k) || k <= 0 || (k & (k - 1)) || ir_vec_range(P, e->m.lhs, 0).lo < 0)
      return -1;
    return ir_vec_int_shr(P, e, ir_log2(k), w, depth);
  default:
    return -1;
  }
  int a = ir_vec_int(P, e->m.lhs, w, depth + 1);
  int b = a < 0 ? -1 : ir_vec_int(P, e->m.rhs, w, depth + 1);
  if (b < 0)
    return -1;
  // a*b + c、c - a*b は 1 命令に（ほかで使わない掛け算だけ。元の掛け算の節は使われなくなり、ir_dce が消す）
  if (op == VO_ADD || op == VO_SUB)
    for (int i = 0; i < 2; i++) {
      int m = i ? a : b, o = i ? b : a;
      VecNode *x = &P->nodes[m];
      if (x->kind == VN_OP && x->op == VO_MUL && !x->uses && m != o && (op == VO_ADD || !i))
        return ir_vec_op(P, VC_INT, w, op == VO_ADD ? VO_MLA : VO_MLS, x->a, x->b, o);
    }
  return ir_vec_op(P, VC_INT, w, op, a, b, -1);
}

// 前に計算した値 v を幅 w で使う
int ir_vec_use(VecPlan *P, VecVal v, int w) {
  if (v.node < 0)
    return -1;
  return ir_vec_conv(P, v.node, w, !ir_vec_fits_u(v.r, P->nodes[v.node].w));
}

// 整数の式 e を、下 w バイトが合うレーンの節にする。扱えなければ -1
int ir_vec_int(VecPlan *P, Node *e, int w, int depth) {
  if (!e || depth > 16 || e->dfr_from || e->dfr_dest)
    return -1;
  if (e->kind == ND_NULL_EXPR)
    return ir_vec_use(P, P->cur, w);
  if (ir_vec_class(e->ty) != VC_INT)
    return -1;
  if (ir_vec_invariant(P, e, 0))
    return ir_vec_inv(P, e, VC_INT, w);
  switch (e->kind) {
  case ND_VAR: {
    if (!ir_is_ssa_node(e))
      return -1;
    int i = ir_vec_find_tmp(P, e->m.var);
    if (i >= 0)
      return ir_vec_use(P, P->tmp[i].v, w);
    if (e->m.var == P->var)
      return ir_vec_iv(P, w);
    return -1;    // 前の回の値を使う変数
  }
  case ND_COND: {
    bool max;
    Node *l, *r;
    if (ir_vec_minmax(e->ctrl.cond, e->ctrl.then, e->ctrl.els, &max, &l, &r))
      return ir_vec_int_minmax(P, e, w, depth);
    return ir_vec_select(P, e, VC_INT, w, depth);
  }
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: case ND_NOT: case ND_LOGAND: case ND_LOGOR: {
    int m = ir_vec_conv(P, ir_vec_mask(P, e, depth + 1), w, true);     // 全部 1 → 1
    return ir_vec_shift(P, w, VO_USHR, m, w * 8 - 1);
  }
  case ND_DEREF:
  case ND_MEMBER:
    return ir_vec_conv(P, ir_vec_load(P, e), w, ir_is_signed(e->ty));
  case ND_POS:
    return ir_vec_int(P, e->m.lhs, w, depth + 1);
  case ND_CAST: {
    Node *x = e->m.lhs;
    if (x->kind == ND_VAR && x->m.var == P->var && (w <= e->ty->size))
      return ir_vec_iv(P, w);      // (int)V: 下だけ
    VecClass from = ir_vec_class(x->ty);
    if (from == VC_F32) {
      if (P->incond || P->mask >= 0)
        return -1;
      int a = ir_vec_fp(P, x, depth + 1);
      a = ir_vec_op(P, VC_INT, 4, ir_is_signed(e->ty) ? VO_FCVTZS : VO_FCVTZU, a, -1, -1);
      // 狭い型への変換は、範囲を超えれば未定義動作なので、広げ直さなくても同じ
      return ir_vec_conv(P, a, w, false);
    }
    if (from != VC_INT)
      return -1;
    int inner = e->ty->size;
    // 元の値の範囲が型に収まる変換は、値が変わらない
    if (w <= inner || ir_vec_within(ir_vec_range(P, x, 0), ir_vec_type_range(e->ty))) {
      if (w <= x->ty->size)
        return ir_vec_int(P, x, w, depth + 1);
      return ir_vec_conv(P, ir_vec_int(P, x, x->ty->size, depth + 1), w, ir_is_signed(x->ty));
    }
    return ir_vec_conv(P, ir_vec_int(P, x, inner, depth + 1), w, ir_is_signed(e->ty));
  }
  case ND_NEG:
  case ND_BITNOT:
    return ir_vec_op(P, VC_INT, w, e->kind == ND_BITNOT ? VO_NOT : VO_NEG, ir_vec_int(P, e->m.lhs, w, depth + 1), -1, -1);
  default:
    return ir_vec_int_binary(P, e, w, depth);
  }
}

//
// 浮動小数点の式
//

// 1 つの式の中の a*b + c（スカラーの計算と同じところで、同じようにまとめる。丸めの回数が変わると答えが変わるため）
static int ir_vec_contract(VecPlan *P, Node *e, VecClass cls, bool *matched, int depth) {
  IrOp op;
  Node *n[3];
  int w = e->ty->size;
  *matched = ir_fp_contract_match(e, &op, n);
  if (!*matched)
    return -1;
  int a = ir_vec_fp(P, n[0], depth + 1);
  int b = a < 0 ? -1 : ir_vec_fp(P, n[1], depth + 1);
  int c = b < 0 ? -1 : ir_vec_fp(P, n[2], depth + 1);
  if (op == IR_FNMSUB)        // a*b - c = a*b + (-c)
    c = ir_vec_op(P, cls, w, VO_FNEG, c, -1, -1);
  if (c < 0)
    return -1;
  return ir_vec_op(P, cls, w, op == IR_FMSUB ? VO_FMLS : VO_FMLA, a, b, c);
}

int ir_vec_fp(VecPlan *P, Node *e, int depth) {
  if (!e || depth > 16 || e->dfr_from || e->dfr_dest)
    return -1;
  if (e->kind == ND_NULL_EXPR)
    return P->cur.node;
  VecClass cls = ir_vec_class(e->ty);
  if (cls != VC_F32 && cls != VC_F64)
    return -1;
  int w = e->ty->size;
  if (ir_vec_invariant(P, e, 0)) {
    Node *x = e;
    while (x->kind == ND_CAST || x->kind == ND_NEG)
      x = x->m.lhs;
    if ((P->incond || P->mask >= 0) && x->kind != ND_NUM && (x != e || x->kind == ND_ADD || x->kind == ND_SUB ||
                                                            x->kind == ND_MUL || x->kind == ND_DIV))
      return -1;    // 下の計算と同じ理由
    return ir_vec_inv(P, e, cls, w);
  }
  switch (e->kind) {
  case ND_VAR: {
    int i = ir_is_ssa_node(e) ? ir_vec_find_tmp(P, e->m.var) : -1;
    return i >= 0 ? P->tmp[i].v.node : -1;
  }
  case ND_DEREF:
  case ND_MEMBER:
    return ir_vec_load(P, e);
  case ND_POS:
    return ir_vec_fp(P, e->m.lhs, depth + 1);
  case ND_CAST: {
    Node *x = e->m.lhs;
    VecClass from = ir_vec_class(x->ty);
    if (from == cls)
      return ir_vec_fp(P, x, depth + 1);
    if (from != VC_INT || cls != VC_F32 || P->incond || P->mask >= 0)
      return -1;
    int a = x->ty->size == 4 ? ir_vec_int(P, x, 4, depth + 1)
                             : ir_vec_conv(P, ir_vec_int(P, x, x->ty->size, depth + 1), 4, ir_is_signed(x->ty));
    return ir_vec_op(P, cls, 4, x->ty->size < 4 || ir_is_signed(x->ty) ? VO_SCVTF : VO_UCVTF, a, -1, -1);
  }
  case ND_COND:
    return ir_vec_select(P, e, cls, w, depth);
  case ND_NEG:
    return ir_vec_op(P, cls, w, VO_FNEG, ir_vec_fp(P, e->m.lhs, depth + 1), -1, -1);
  case ND_DIV: {      // 2 のべき乗の定数で割る: 逆数を掛ける（ir_binary と同じ）
    FPVal d = {0};
    if (P->incond || P->mask >= 0 || !is_const_fp(e->m.rhs, &d))
      return -1;
    uint64_t inv = ir_fp_recip(w == 4 ? d.chunk32[0] : d.chunk[0], w);
    int a = inv ? ir_vec_fp(P, e->m.lhs, depth + 1) : -1;
    if (a < 0)
      return -1;
    Node *r = ir_alloc(sizeof(Node));
    *r = (Node){.kind = ND_NUM, .ty = e->ty, .tok = e->tok};
    if (w == 4) {
      union { uint32_t u; float f; } x = {(uint32_t)inv};
      r->num.fval = x.f;
    } else {
      union { uint64_t u; double f; } x = {inv};
      r->num.fval = x.f;
    }
    int b = ir_vec_inv(P, r, cls, w);
    return b < 0 ? -1 : ir_vec_op(P, cls, w, VO_FMUL, a, b, -1);
  }
  case ND_ADD: case ND_SUB: case ND_MUL: {
    if (P->incond || P->mask >= 0)
      return -1;    // 条件の成り立たない要素の計算で、浮動小数点の例外の印（fetestexcept）が立ちうる
    bool matched;
    int v = ir_vec_contract(P, e, cls, &matched, depth);
    if (matched)
      return v;
    int a = ir_vec_fp(P, e->m.lhs, depth + 1);
    int b = a < 0 ? -1 : ir_vec_fp(P, e->m.rhs, depth + 1);
    if (b < 0)
      return -1;
    return ir_vec_op(P, cls, w, e->kind == ND_ADD ? VO_FADD : e->kind == ND_SUB ? VO_FSUB : VO_FMUL, a, b, -1);
  }
  default:
    return -1;
  }
}
