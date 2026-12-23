// 中間表現: ループのベクトル化の計画（本体の文を調べて、計算の節と読み書きの並びにする）
//
// 整数は、レーン（ベクトルの中の 1 要素分）の幅 w（1・2・4 バイト）を選んで計算する。C では char・short の計算は int に
// 広げてするが、+ - * & | ^ ~ と左シフトの結果の下 w バイトは、入力の下 w バイトだけで決まるので、書き込む幅のまま計算
// してよい。右シフト・最大・最小・割り算・広げる変換は、値そのものが要るので、値の範囲（VecRange）が収まる幅で計算して
// から狭める。

#include "ir_vec_int.h"

static int ir_vec_int(VecPlan *P, Node *e, int w, int depth);
static int ir_vec_fp(VecPlan *P, Node *e, int depth);

// 扱う要素の型
VecClass ir_vec_class(Type *ty) {
  if (!ty || (ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    return VC_NONE;
  if (ty->kind == TY_FLOAT)
    return VC_F32;
  if (ty->kind == TY_DOUBLE)
    return VC_F64;
  if (is_integer(ty) && ty->size <= 4 && ty->kind != TY_BITINT && ty->kind != TY_BOOL)
    return VC_INT;
  return VC_NONE;
}

//
// 値の範囲
//
static VecRange ir_vec_type_range(Type *ty) {
  int bits = ty->size * 8;
  if (ir_is_signed(ty))
    return (VecRange){-(1LL << (bits - 1)), (1LL << (bits - 1)) - 1};
  return (VecRange){0, (1LL << bits) - 1};
}

static bool ir_vec_within(VecRange a, VecRange b) { return a.lo >= b.lo && a.hi <= b.hi; }

static bool ir_vec_fits_u(VecRange r, int w) { return r.lo >= 0 && r.hi < (1LL << (w * 8)); }

static bool ir_vec_fits_s(VecRange r, int w) { return r.lo >= -(1LL << (w * 8 - 1)) && r.hi < (1LL << (w * 8 - 1)); }

static bool ir_vec_const_node(Node *n, int64_t *v) {
  while (n->kind == ND_CAST && ir_vec_class(n->ty) == VC_INT && ir_vec_class(n->m.lhs->ty) == VC_INT &&
         n->ty->size >= n->m.lhs->ty->size)
    n = n->m.lhs;
  if (n->kind != ND_NUM || !is_integer(n->ty))
    return false;
  *v = eval_sign_extend(n->ty, n->num.val);
  return true;
}

static int ir_vec_find_tmp(VecPlan *P, Obj *var) {
  for (int i = 0; i < P->ntmp; i++)
    if (P->tmp[i].var == var)
      return i;
  return -1;
}

static bool ir_vec_minmax(Node *cond, Node *t, Node *f, bool *max, Node **l, Node **r);

// 32 ビット以下の整数の式 e の値の範囲（型の範囲より狭くわかるとき）
static VecRange ir_vec_range(VecPlan *P, Node *e, int depth) {
  VecRange ty = ir_vec_type_range(e->ty), a, b, r;
  int64_t k;
  if (depth > 16)
    return ty;
  switch (e->kind) {
  case ND_NUM:
    k = eval_sign_extend(e->ty, e->num.val);
    return (VecRange){k, k};
  case ND_NULL_EXPR:
    return P->cur.r;
  case ND_VAR: {
    int i = ir_vec_find_tmp(P, e->m.var);
    return i >= 0 && P->tmp[i].v.node >= 0 ? P->tmp[i].v.r : ty;
  }
  case ND_CAST:
    if (ir_vec_class(e->m.lhs->ty) != VC_INT)
      return ty;
    r = ir_vec_range(P, e->m.lhs, depth + 1);
    break;
  case ND_POS:
    return ir_vec_range(P, e->m.lhs, depth + 1);
  case ND_NEG:
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    r = (VecRange){-a.hi, -a.lo};
    break;
  case ND_COND: {
    bool max;
    Node *x, *y;
    if (!ir_vec_minmax(e->ctrl.cond, e->ctrl.then, e->ctrl.els, &max, &x, &y))
      return ty;
    a = ir_vec_range(P, x, depth + 1);
    b = ir_vec_range(P, y, depth + 1);
    r = max ? (VecRange){MAX(a.lo, b.lo), MAX(a.hi, b.hi)} : (VecRange){MIN(a.lo, b.lo), MIN(a.hi, b.hi)};
    break;
  }
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    b = ir_vec_range(P, e->m.rhs, depth + 1);
    if (e->kind == ND_ADD) {
      r = (VecRange){a.lo + b.lo, a.hi + b.hi};
    } else if (e->kind == ND_SUB) {
      r = (VecRange){a.lo - b.hi, a.hi - b.lo};
    } else if (e->kind == ND_MUL) {
      // 32 ビットどうし（符号なしの最大どうしだけ 64 ビットの符号つきを超えるので、先に外す）
      if (a.hi > INT32_MAX && b.hi > INT32_MAX)
        return ty;
      int64_t p[4] = {a.lo * b.lo, a.lo * b.hi, a.hi * b.lo, a.hi * b.hi};
      r = (VecRange){MIN(MIN(p[0], p[1]), MIN(p[2], p[3])), MAX(MAX(p[0], p[1]), MAX(p[2], p[3]))};
    } else if (a.lo < 0 || b.lo < 0) {
      if (e->kind != ND_BITAND || (a.lo < 0 && b.lo < 0))
        return ty;
      r = (VecRange){0, a.lo < 0 ? b.hi : a.hi};    // 負でないほうを超えない
    } else if (e->kind == ND_BITAND) {
      r = (VecRange){0, MIN(a.hi, b.hi)};
    } else {
      int64_t m = 1;
      while (m <= MAX(a.hi, b.hi))
        m *= 2;
      r = (VecRange){0, m - 1};
    }
    break;
  case ND_SHR: case ND_SAR: case ND_SHL: case ND_DIV:
    if (!ir_vec_const_node(e->m.rhs, &k))
      return ty;
    a = ir_vec_range(P, e->m.lhs, depth + 1);
    if (e->kind == ND_DIV) {
      if (k <= 0 || a.lo < 0)
        return ty;
      r = (VecRange){a.lo / k, a.hi / k};
    } else if (k < 0 || k > 31) {
      return ty;
    } else if (e->kind == ND_SHL) {
      if (a.lo < 0)
        return ty;
      r = (VecRange){a.lo << k, a.hi << k};     // 32 ビット << 31 まで
    } else {
      r = (VecRange){a.lo >> k, a.hi >> k};
    }
    break;
  default:
    return ty;
  }
  return ir_vec_within(r, ty) ? r : ty;
}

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
  P->steps[P->nsteps++] = (VecStep){P->nnodes, -1, -1, false};
  return P->nnodes++;
}

static int ir_vec_op(VecPlan *P, VecClass cls, int w, int op, int a, int b, int c) {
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

static int ir_vec_leaf(VecPlan *P, VecNodeKind kind, VecClass cls, int w) {
  return ir_vec_new_node(P, (VecNode){.kind = kind, .cls = cls, .w = w, .a = -1, .b = -1, .c = -1});
}

// 整数の節 v のレーンを幅 w に（狭めるなら下だけ。広げるなら sign で）
static int ir_vec_conv(VecPlan *P, int v, int w, bool sign) {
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
static int ir_vec_new_ref(VecPlan *P, Node *lv, bool store) {
  VecClass cls = ir_vec_class(lv->ty);
  if (!cls || P->nrefs == VEC_MAX_REFS || ir_is_bitfield(lv))
    return -1;
  VecLin l;
  if (!ir_vec_lin_addr(P, lv, &l) || l.c != lv->ty->size)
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
  if (off > 4096 || off < -4096)
    return -1;
  P->refs[P->nrefs] = (VecRef){.lv = lv, .store = store, .ty = lv->ty, .group = g, .off = off};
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
  int v = ir_vec_leaf(P, VN_INV, cls, w);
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
static Node *ir_vec_strip_int(Node *n) {
  while (n->kind == ND_CAST && ir_vec_class(n->ty) == VC_INT && ir_vec_class(n->m.lhs->ty) == VC_INT &&
         (n->ty->size > n->m.lhs->ty->size ? ir_is_signed(n->ty) || !ir_is_signed(n->m.lhs->ty)
                                           : n->ty->size == n->m.lhs->ty->size && n->ty->size == 4))
    n = n->m.lhs;
  return n;
}

// (L op R) ? t : f が整数の最大・最小なら、その向きと 2 つの入力
static bool ir_vec_minmax(Node *cond, Node *t, Node *f, bool *max, Node **l, Node **r) {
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
static int ir_vec_exact(VecRange r, int w, bool type_signed, bool *sign) {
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
  int xw = ir_vec_exact(r, w, ir_is_signed(x->ty), &sign);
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
static int ir_vec_use(VecPlan *P, VecVal v, int w) {
  if (v.node < 0)
    return -1;
  return ir_vec_conv(P, v.node, w, !ir_vec_fits_u(v.r, P->nodes[v.node].w));
}

// 整数の式 e を、下 w バイトが合うレーンの節にする。扱えなければ -1
static int ir_vec_int(VecPlan *P, Node *e, int w, int depth) {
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
  case ND_COND:
    return ir_vec_int_minmax(P, e, w, depth);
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

static int ir_vec_fp(VecPlan *P, Node *e, int depth) {
  if (!e || depth > 16 || e->dfr_from || e->dfr_dest)
    return -1;
  if (e->kind == ND_NULL_EXPR)
    return P->cur.node;
  VecClass cls = ir_vec_class(e->ty);
  if (cls != VC_F32 && cls != VC_F64)
    return -1;
  int w = e->ty->size;
  if (ir_vec_invariant(P, e, 0))
    return ir_vec_inv(P, e, cls, w);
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
    if (from != VC_INT || cls != VC_F32)
      return -1;
    int a = x->ty->size == 4 ? ir_vec_int(P, x, 4, depth + 1)
                             : ir_vec_conv(P, ir_vec_int(P, x, x->ty->size, depth + 1), 4, ir_is_signed(x->ty));
    return ir_vec_op(P, cls, 4, x->ty->size < 4 || ir_is_signed(x->ty) ? VO_SCVTF : VO_UCVTF, a, -1, -1);
  }
  case ND_NEG:
    return ir_vec_op(P, cls, w, VO_FNEG, ir_vec_fp(P, e->m.lhs, depth + 1), -1, -1);
  case ND_ADD: case ND_SUB: case ND_MUL: {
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
  P->steps[P->nsteps++] = (VecStep){v, -1, i, sub};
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
    if (i < 0) {
      if (P->ntmp == VEC_MAX_WRITTEN)
        return false;
      i = P->ntmp++;
      P->tmp[i].var = lv->m.var;
    }
    P->tmp[i].v = v;
    return true;
  }
  if (lv->kind != ND_DEREF && lv->kind != ND_MEMBER)
    return false;
  int r = ir_vec_new_ref(P, lv, true);
  if (r < 0 || P->nsteps == VEC_MAX_NODES + VEC_MAX_STMTS)
    return false;
  P->steps[P->nsteps++] = (VecStep){v.node, r, -1, false};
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

// else のない if の中身が代入 1 つなら、それ
static Node *ir_vec_one_assign(Node *s) {
  Node *t = s->ctrl.then;
  if (!t || s->ctrl.els)
    return NULL;
  while (t->kind == ND_BLOCK && t->blk.body && !t->blk.body->next && !t->blk.local_labels && !t->dfr_from)
    t = t->blk.body;
  if (t->kind != ND_EXPR_STMT || t->dfr_from || t->dfr_dest)
    return NULL;
  t = t->m.lhs;
  while (t && t->kind == ND_CAST && t->ty->kind == TY_VOID)
    t = t->m.lhs;
  return t && t->kind == ND_ASSIGN && !t->dfr_from && !t->dfr_dest ? t : NULL;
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
  case ND_IF: {     // if (x > m) m = x;
    Node *as = ir_vec_one_assign(s);
    return as && ir_vec_red_var(P, as->m.lhs) &&
           ir_vec_reduce_minmax(P, as->m.lhs, s->ctrl.cond, as->m.rhs, as->m.lhs);
  }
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
  case ND_IF: {
    Node *as = ir_vec_one_assign(n);
    return as && as->m.lhs->kind == ND_VAR && ir_vec_find_written(P, as, depth + 1);
  }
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
  P->cur.node = -1;
  if (!body || !ir_vec_find_written(P, body, 0) || !ir_vec_stmt(P, body) || !P->ngroups)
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
