// 中間表現: ループのベクトル化（2026-12-23。GCC の -ftree-vectorize と同じ考え方。-fno-tree-vectorize でしない）
//
// for (...; V < E; V++) のいちばん内側のループで、本体が「続いた番地の要素の読み書きと計算」だけのとき、VEC_IL 個の
// ベクトル（16 バイト）ずつ進めるループを、今のスカラーのループの前に置く:
//
//   n = E - V
//   if (n が少ない || 配列どうしが近くで重なっている) goto スカラー
//   do { ベクトルで B 個分 } while (残りが B 個以上)
//   V += 済ませた数
//   スカラー: 今までのループ（残りと、ベクトルにできなかったとき）
//
// 答えは変えない: 浮動小数点は要素ごとに同じ計算（積和にまとめる所も同じ）で、足す順番の変わるもの（合計）は扱わない。
// 配列の重なりは実行のときに調べる。1 回の中で、後の回の要素を先に読み書きしてしまうのは、文の順で前の読み書き X と
// 後の読み書き Y の番地の差 Y - X が 0 より大きく W（1 回に進む量）より小さいときだけなので、それを避ける。
// 境界のそろっていない 16 バイトの読み書きを使うので、MMU を有効にする前に動くカーネルには使わない（Makefile）。

#include "ir_vec_int.h"

static bool ir_vec_widens(Type *from, Type *to) {
  if (!is_integer(from) || !is_integer(to) || to->kind == TY_BITINT || to->kind == TY_BOOL)
    return false;
  if (to->size == from->size)
    return ir_is_signed(from) == ir_is_signed(to);
  return to->size > from->size && (!ir_is_signed(from) || ir_is_signed(to));
}

// 値の変わらない変換を外す
static Node *ir_vec_strip(Node *n) {
  while (n->kind == ND_CAST && ir_vec_widens(n->m.lhs->ty, n->ty))
    n = n->m.lhs;
  return n;
}

// 数えるループの条件 V < E・V <= E（E > V・E >= V も）
typedef struct {
  Node *bound;      // E（比べる型に変換したもの）
  bool incl;        // <=
  bool wide;        // 64 ビットで比べる（E - V があふれうるので、先に条件そのものを調べる）
} VecCond;

static bool ir_vec_cond(VecPlan *P, Node *cond, VecCond *c) {
  int k = cond->kind;
  if (k != ND_LT && k != ND_LE && k != ND_GT && k != ND_GE)
    return false;
  bool up = k == ND_LT || k == ND_LE;
  Node *v = up ? cond->m.lhs : cond->m.rhs, *e = up ? cond->m.rhs : cond->m.lhs;
  Node *x = ir_vec_strip(v);
  Type *cty = v->ty, *vty = P->var->ty;
  if (x->kind != ND_VAR || !ir_is_ssa_node(x) || x->m.var != P->var || !is_integer(cty) ||
      (cty->size != 4 && cty->size != 8) || !ir_vec_invariant(P, e, 0))
    return false;
  c->bound = e;
  c->incl = k == ND_LE || k == ND_GE;
  c->wide = cty->size == 8;
  if (!ir_is_signed(vty)) {
    // 符号なしは回り込みが決まっている: V <= 最大値 や、V より広い E は終わらないことがあるので扱わない
    if (c->incl || ir_vec_strip(e)->ty->size > vty->size)
      return false;
  }
  return true;
}

static IrInst *ir_vec_value(IrVecOp op, int esz, IrInst *a, IrInst *b, IrInst *c) {
  IrInst *in = ir_new(IR_VEC);
  in->imm = op;
  in->size = esz;
  in->a = a;
  in->b = b;
  in->c = c;
  in->fp = true;
  in->fsz = VEC_BYTES;
  if (c)
    in->hint = c;     // fmla などは足す側のレジスタに書く
  return ir_emit(in);
}

static Type *ir_vec_elem_ty(VecClass cls) { return cls == VC_F64 ? ty_double : cls == VC_F32 ? ty_float : ty_int; }

static IrInst *ir_vec_offset(IrInst *p, int64_t off) { return off ? ir_bin(IR_ADD, p, ir_const(off)) : p; }

static IrInst *ir_vec_load(IrInst *addr, VecClass cls) {
  IrInst *in = ir_load(addr, ir_vec_elem_ty(cls));
  in->size = VEC_BYTES;
  in->sign = false;
  in->fp = true;
  in->fsz = VEC_BYTES;
  return in;
}

// 仲間 i と j の番地の差 D = j - i が、避ける範囲（L < D < H）にあれば no へ。ないとわかっていれば何もしない。
// 必ず重なる順なら false（仲間の中の読み書きは、差が定数なのでここで決まる）
static bool ir_vec_overlap(VecPlan *P, int i, int j, int64_t *lo, int64_t *hi) {
  int64_t W = VEC_BYTES * VEC_IL;
  *lo = INT64_MAX;
  *hi = INT64_MIN;
  for (int x = 0; x < P->nrefs; x++)
    for (int y = x + 1; y < P->nrefs; y++) {
      VecRef *X = &P->refs[x], *Y = &P->refs[y];    // X は Y より前に出てくる
      if (!X->store && !Y->store)
        continue;
      // 型の違う読み書きも調べる（共用体の u.i[i] と u.f[i - 1] は重なる。型の規則で省けるが、比べ 1 つなので省かない）
      int64_t l;
      if (X->group == i && Y->group == j)
        l = X->off - Y->off;            // 0 < D + Y.off - X.off < W
      else if (X->group == j && Y->group == i)
        l = Y->off - X->off - W;        // 0 < Y.off - D - X.off < W
      else
        continue;
      if (i == j) {
        if (l < 0 && 0 < l + W)
          return false;
        continue;
      }
      *lo = MIN(*lo, l);
      *hi = MAX(*hi, l + W);
    }
  return true;
}

static bool ir_vec_static_ok(VecPlan *P) {
  int64_t lo, hi;
  for (int g = 0; g < P->ngroups; g++)
    if (!ir_vec_overlap(P, g, g, &lo, &hi))
      return false;
  return true;
}

// 重なりを実行のときに調べる
static void ir_vec_check_overlap(VecPlan *P, IrInst **base, IrBlock *no) {
  for (int i = 0; i < P->ngroups; i++)
    for (int j = i + 1; j < P->ngroups; j++) {
      int64_t lo, hi;
      ir_vec_overlap(P, i, j, &lo, &hi);
      if (lo > hi || ir_vec_distinct(&P->groups[i].lin, &P->groups[j].lin))
        continue;
      // lo < D < hi なら避ける: (unsigned)(D - lo - 1) < hi - lo - 1
      IrInst *d = ir_vec_offset(ir_bin(IR_SUB, base[j], base[i]), -lo - 1);
      IrInst *c = ir_bin(IR_CMP, d, ir_const(hi - lo - 1));
      c->cond = CC_HS;
      IrBlock *ok = ir_new_block();
      ir_branch(c, ok, no);
      ir_seal(ok);
      ir_cur = ok;
    }
}

// ループをまたぐベクトルの変数の型（ir_read_var が作る合流が fsz 16 の値になる）
static Type *ir_vec_ty(void) {
  Type *ty = ir_alloc(sizeof(Type));
  *ty = *ty_float;
  ty->size = ty->align = VEC_BYTES;
  return ty;
}

// 合計の 1 回分: まとめる値が掛け算なら積和に
static IrInst *ir_vec_accum(int op, bool sub, IrInst *acc, IrInst *v) {
  if (op != VO_ADD)
    return ir_vec_value(op, 4, acc, v, NULL);
  if (v->op == IR_VEC && v->imm == VO_MUL)
    return ir_vec_value(sub ? VO_MLS : VO_MLA, 4, v->a, v->b, acc);
  return ir_vec_value(sub ? VO_SUB : VO_ADD, 4, acc, v, NULL);
}

// 要素をまとめて、変数の型の値に
static IrInst *ir_vec_across(int op, IrInst *v, Type *ty) {
  static const int across[] = {[VO_ADD] = VO_ADDV, [VO_SMAX] = VO_SMAXV, [VO_SMIN] = VO_SMINV,
                               [VO_UMAX] = VO_UMAXV, [VO_UMIN] = VO_UMINV};
  IrInst *in = ir_new(IR_VEC);
  in->imm = across[op];
  in->size = 4;
  in->a = v;
  return ir_normalize(ir_emit(in), ty);
}

// ベクトルのループの 1 回分。ptr は仲間ごとの今の番地、iv は V の値、red はまとめる変数
static void ir_vec_body(VecPlan *P, IrInst **ptr, IrInst **inv, IrInst **iv, Obj *red) {
  IrInst *val[VEC_MAX_NODES][VEC_IL];
  for (int s = 0; s < P->nsteps; s++) {
    VecStep *st = &P->steps[s];
    VecNode *n = &P->nodes[st->node];
    for (int k = 0; k < VEC_IL; k++) {
      if (st->red >= 0) {
        Obj *o = &red[st->red * VEC_IL + k];
        ir_write_var(o, ir_cur, ir_vec_accum(P->reds[st->red].op, st->sub, ir_read_var(o, ir_cur), val[st->node][k]));
      } else if (st->ref >= 0) {
        VecRef *r = &P->refs[st->ref];
        IrInst *in = ir_store(ir_vec_offset(ptr[r->group], r->off + k * VEC_BYTES), val[st->node][k],
                              ir_vec_elem_ty(r->cls));
        in->size = VEC_BYTES;
      } else if (n->kind == VN_INV) {
        val[st->node][k] = inv[st->node];
      } else if (n->kind == VN_IV) {
        val[st->node][k] = iv[k];
      } else if (n->kind == VN_LOAD) {
        VecRef *r = &P->refs[n->ref];
        val[st->node][k] = ir_vec_load(ir_vec_offset(ptr[r->group], r->off + k * VEC_BYTES), r->cls);
      } else {
        val[st->node][k] = ir_vec_value(n->op, P->esz, val[n->a][k], n->b < 0 ? NULL : val[n->b][k],
                                        n->c < 0 ? NULL : val[n->c][k]);
      }
    }
  }
}

// ループ node（for_init は済んでいる）の前に、ベクトルのループを置く。扱えなければ何もしないで false
bool ir_vectorize(Node *node) {
  Node *cond = node->ctrl.cond, *inc = node->ctrl.for_inc;
  Obj *var;
  int64_t step;
  if (!cond || !inc || !node->ctrl.then || !ir_loop_step(inc, &var, &step) || step != 1 ||
      (var->ty->size != 4 && var->ty->size != 8) || var->ty->kind == TY_BITINT || ir_is_term(ir_cur->last))
    return false;
  VecPlan *P = ir_alloc(sizeof(VecPlan));
  P->var = var;
  VecCond vc;
  // 条件の E は、本体が書き換える変数を集めた後（ir_vec_plan）に調べる
  if (!ir_vec_plan(P, node->ctrl.then) || !ir_vec_cond(P, cond, &vc) || !ir_vec_static_ok(P))
    return false;
  int64_t block = VEC_BYTES / P->esz * VEC_IL;
  // 本体の中の変数の、終わった後の値は、スカラーのループの最後の 1 回が決める（1 回は残す）
  int64_t least = block + (P->ntmp ? 1 : 0);
  IrInst *v0 = ir_read_var(var, ir_cur);
  int64_t e;
  if (v0->op == IR_CONST && is_const_expr(vc.bound, &e) && e - v0->imm + vc.incl < least)
    return false;     // 回数が少ないとわかっている

  int mark = ir_nvals;
  IrBlock *scalar = ir_new_block();
  if (vc.wide) {
    IrBlock *b = ir_new_block();
    ir_cond(cond, b, scalar);
    ir_seal(b);
    ir_cur = b;
  }
  IrInst *vv = ir_cast(ir_read_var(var, ir_cur), var->ty, ty_long);
  IrInst *n = ir_bin(IR_SUB, ir_cast(ir_expr(vc.bound), vc.bound->ty, ty_long), vv);
  if (vc.incl)
    n = ir_bin(IR_ADD, n, ir_const(1));
  IrInst *c = ir_bin(IR_CMP, n, ir_const(least));
  c->cond = vc.wide ? CC_HS : CC_GE;
  IrBlock *pre = ir_new_block();
  ir_branch(c, pre, scalar);
  ir_seal(pre);
  ir_cur = pre;

  IrInst *base[VEC_MAX_GROUPS];
  for (int g = 0; g < P->ngroups; g++)
    base[g] = ir_addr(P->groups[g].lv);
  ir_vec_check_overlap(P, base, scalar);

  IrInst *inv[VEC_MAX_NODES];
  for (int i = 0; i < P->nnodes; i++)
    if (P->nodes[i].kind == VN_INV)
      inv[i] = ir_vec_value(VO_DUP, P->esz, ir_expr(P->nodes[i].inv), NULL, NULL);
  if (P->ntmp)
    n = ir_bin(IR_SUB, n, ir_const(1));
  IrInst *done = ir_bin(IR_AND, n, ir_const(-block));
  IrInst *end = ir_bin(IR_ADD, base[0], ir_bin(IR_SHL, done, ir_const(P->esz == 8 ? 3 : 2)));

  Obj *pv = ir_alloc(sizeof(Obj) * P->ngroups);     // 仲間ごとの番地を進める変数
  for (int g = 0; g < P->ngroups; g++) {
    pv[g].ty = ty_ulong;
    ir_write_var(&pv[g], ir_cur, base[g]);
  }
  Type *vty = ir_vec_ty();
  Obj *red = ir_alloc(sizeof(Obj) * (P->nreds * VEC_IL + 1));
  for (int i = 0; i < P->nreds * VEC_IL; i++) {
    VecRed *r = &P->reds[i / VEC_IL];
    red[i].ty = vty;
    ir_write_var(&red[i], ir_cur, r->op == VO_ADD ? ir_vec_value(VO_ZERO, 4, NULL, NULL, NULL)
                                                  : ir_vec_value(VO_DUP, 4, ir_read_var(r->var, ir_cur), NULL, NULL));
  }
  // V の値: {V, V+1, V+2, V+3} から、1 回ごとに block を足す
  Obj *ivo = ir_alloc(sizeof(Obj) * VEC_IL);
  IrInst *four = NULL, *stepv = NULL;
  if (P->uses_iv) {
    four = ir_vec_value(VO_DUP, 4, ir_const(4), NULL, NULL);
    stepv = ir_vec_value(VO_DUP, 4, ir_const(block), NULL, NULL);
    IrInst *x = ir_vec_value(VO_ADD, 4, ir_vec_value(VO_DUP, 4, vv, NULL, NULL),
                             ir_vec_value(VO_PAIR, 8, ir_const(1LL << 32), ir_const(3LL << 32 | 2), NULL), NULL);
    ivo[0].ty = vty;
    ir_write_var(&ivo[0], ir_cur, x);
  }
  IrBlock *loop = ir_new_block(), *out = ir_new_block();
  ir_jump(loop);
  ir_cur = loop;
  IrInst *ptr[VEC_MAX_GROUPS];
  for (int g = 0; g < P->ngroups; g++)
    ptr[g] = ir_read_var(&pv[g], ir_cur);
  IrInst *iv[VEC_IL] = {0};
  if (P->uses_iv) {
    iv[0] = ir_read_var(&ivo[0], ir_cur);
    for (int k = 1; k < VEC_IL; k++)
      iv[k] = ir_vec_value(VO_ADD, 4, iv[k - 1], four, NULL);
    ir_write_var(&ivo[0], ir_cur, ir_vec_value(VO_ADD, 4, iv[0], stepv, NULL));
  }
  ir_vec_body(P, ptr, inv, iv, red);
  for (int g = 0; g < P->ngroups; g++)
    ir_write_var(&pv[g], ir_cur, ir_bin(IR_ADD, ptr[g], ir_const(VEC_BYTES * VEC_IL)));
  c = ir_bin(IR_CMP, ir_read_var(&pv[0], ir_cur), end);
  c->cond = CC_NE;
  ir_branch(c, loop, out);
  ir_seal(loop);
  ir_seal(out);
  ir_cur = out;
  for (int i = 0; i < P->nreds; i++) {
    VecRed *r = &P->reds[i];
    IrInst *x = ir_read_var(&red[i * VEC_IL], ir_cur);
    for (int k = 1; k < VEC_IL; k++)
      x = ir_vec_value(r->op, 4, x, ir_read_var(&red[i * VEC_IL + k], ir_cur), NULL);
    x = ir_vec_across(r->op, x, r->var->ty);
    if (r->op == VO_ADD)    // 最大・最小は、始めの値も入れてある
      x = ir_normalize(ir_bin(IR_ADD, ir_read_var(r->var, ir_cur), x), r->var->ty);
    ir_write_var(r->var, ir_cur, x);
  }
  ir_write_var(var, ir_cur, ir_cast(ir_bin(IR_ADD, vv, done), ty_long, var->ty));
  ir_jump(scalar);
  ir_seal(scalar);
  ir_cur = scalar;
  ir_dup_range(mark, ir_nvals);   // インライン展開の大きさには数えない
  return true;
}
