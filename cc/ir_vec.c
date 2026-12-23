// 中間表現: ループのベクトル化（2026-12-23。GCC の -ftree-vectorize と同じ考え方。-fno-tree-vectorize でしない）
//
// for (...; V < E; V++) のいちばん内側のループで、本体が「続いた番地の要素の読み書きと計算」だけのとき、16 バイトの
// ベクトルで B 個（P->block）ずつ進めるループを、今のスカラーのループの前に置く:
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

bool ir_vec_cond(VecPlan *P, Node *cond, VecCond *c) {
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

IrInst *ir_vec_offset(IrInst *p, int64_t off) { return off ? ir_bin(IR_ADD, p, ir_const(off)) : p; }

static IrInst *ir_vec_load(IrInst *addr, Type *ty) {
  IrInst *in = ir_load(addr, ty);
  in->size = VEC_BYTES;
  in->sign = false;
  in->fp = true;
  in->fsz = VEC_BYTES;
  return in;
}

// 仲間 i と j の番地の差 D = j - i が、避ける範囲（L < D < H）にあれば no へ。ないとわかっていれば何もしない。
// 必ず重なる順なら false（仲間の中の読み書きは、差が定数なのでここで決まる）
static bool ir_vec_overlap(VecPlan *P, int i, int j, int64_t *lo, int64_t *hi) {
  int64_t W = P->block * P->groups[i].lin.c;    // 1 回に進む量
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
    if (P->groups[g].m == 1 && !ir_vec_overlap(P, g, g, &lo, &hi))
      return false;
  return true;
}

void ir_vec_require(IrInst *a, IrInst *b, int cond, IrBlock *no) {
  IrInst *c = ir_bin(IR_CMP, a, b);
  c->cond = cond;
  IrBlock *ok = ir_new_block();
  ir_branch(c, ok, no);
  ir_seal(ok);
  ir_cur = ok;
}

// 仲間 g の読み書きが、base からどこまで広がるか（最初の要素の始めと終わり）
void ir_vec_extent(VecPlan *P, int g, int64_t *lo, int64_t *hi, bool *store) {
  *lo = INT64_MAX;
  *hi = INT64_MIN;
  *store = false;
  for (int i = 0; i < P->nrefs; i++)
    if (P->refs[i].group == g) {
      *lo = MIN(*lo, P->refs[i].off);
      *hi = MAX(*hi, P->refs[i].off);
      *store |= P->refs[i].store;
    }
}

// 重なりを実行のときに調べる。n は回数
static void ir_vec_check_overlap(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no) {
  for (int i = 0; i < P->ngroups; i++)
    for (int j = i + 1; j < P->ngroups; j++) {
      if (P->groups[i].inner || P->groups[j].inner)
        continue;       // ir_vec_check_nest が調べる
      if (ir_vec_distinct(&P->groups[i].lin, &P->groups[j].lin))
        continue;
      int64_t lo, hi;
      if (P->groups[i].lin.c == P->groups[j].lin.c && P->groups[i].m == 1 && P->groups[j].m == 1 && !P->inner) {
        ir_vec_overlap(P, i, j, &lo, &hi);
        if (lo > hi)
          continue;
        // lo < D < hi なら避ける: (unsigned)(D - lo - 1) < hi - lo - 1
        ir_vec_require(ir_vec_offset(ir_bin(IR_SUB, base[j], base[i]), -lo - 1), ir_const(hi - lo - 1), CC_HS, no);
        continue;
      }
      // 要素の大きさが違うか、飛び飛び（読み書きをまとめるので、順も変わる）: 全体が離れているときだけ。D = j - i で、D + lo_j >= n * c_i + hi_i か、
      // -D + lo_i >= n * c_j + hi_j（番地の差は符号つきで比べられる）
      int64_t li, hi_i, lj, hj;
      bool si, sj;
      ir_vec_extent(P, i, &li, &hi_i, &si);
      ir_vec_extent(P, j, &lj, &hj, &sj);
      if (!si && !sj)
        continue;
      IrInst *d = ir_bin(IR_SUB, base[j], base[i]);
      IrInst *ei = ir_vec_offset(ir_bin(IR_MUL, n, ir_const(P->groups[i].lin.c)), hi_i - lj);
      IrInst *ej = ir_vec_offset(ir_bin(IR_MUL, n, ir_const(P->groups[j].lin.c)), hj - li);
      IrInst *c = ir_bin(IR_CMP, d, ei);
      c->cond = CC_GE;
      IrBlock *ok = ir_new_block(), *other = ir_new_block();
      ir_branch(c, ok, other);
      ir_seal(other);
      ir_cur = other;
      c = ir_bin(IR_CMP, ir_un(IR_NEG, d), ej);
      c->cond = CC_GE;
      ir_branch(c, ok, no);
      ir_seal(ok);
      ir_cur = ok;
    }
}

// 変わらないとみなす読み出しが、書き込みの範囲に入っていないか
static void ir_vec_check_invloads(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no) {
  for (int g = 0; g < P->ngroups; g++) {
    int64_t lo = INT64_MAX, hi = INT64_MIN, c = P->groups[g].lin.c;
    for (int i = 0; i < P->nrefs; i++)
      if (P->refs[i].group == g && P->refs[i].store) {
        lo = MIN(lo, P->refs[i].off);
        hi = MAX(hi, P->refs[i].off);
      }
    for (int i = 0; i < P->ninvload && lo <= hi; i++) {
      VecLin l;
      if (ir_vec_lin_addr(P, P->invload[i], &l) && ir_vec_distinct(&l, &P->groups[g].lin))
        continue;
      // 重なる: base + lo - size < 番地 < base + hi + n * c。(unsigned)(番地 - base - lo + size - 1) < 幅
      int size = P->invload[i]->ty->size;
      IrInst *d = ir_bin(IR_SUB, ir_addr(P->invload[i]), base[g]);
      ir_vec_require(ir_vec_offset(d, size - 1 - lo),
                     ir_vec_offset(ir_bin(IR_MUL, n, ir_const(c)), hi - lo + size - 1), CC_HS, no);
    }
  }
}

// ループをまたぐベクトルの変数の型（ir_read_var が作る合流が fsz 16 の値になる）
static Type *ir_vec_ty(void) {
  Type *ty = ir_alloc(sizeof(Type));
  *ty = *ty_float;
  ty->size = ty->align = VEC_BYTES;
  return ty;
}

// 合計の 1 回分: まとめる値が掛け算なら積和に、隣どうしの足し算ならそのまま足し込む形に
static IrInst *ir_vec_accum(VecRed *r, bool sub, IrInst *acc, IrInst *v) {
  if (r->op != VO_ADD)
    return ir_vec_value(r->op, r->w, acc, v, NULL);
  if (v->op == IR_VEC && v->imm == VO_MUL)
    return ir_vec_value(sub ? VO_MLS : VO_MLA, 4, v->a, v->b, acc);
  if (v->op == IR_VEC && !sub && (v->imm == VO_UADDLP || v->imm == VO_SADDLP))
    return ir_vec_value(v->imm == VO_UADDLP ? VO_UADALP : VO_SADALP, 4, v->a, NULL, acc);
  return ir_vec_value(sub ? VO_SUB : VO_ADD, 4, acc, v, NULL);
}

static bool ir_vec_op_signed(int op) { return op == VO_SMAX || op == VO_SMIN; }

// 最大・最小の始めの値（レーンの型の、いちばん負けやすい値）
static int64_t ir_vec_identity(VecRed *r) {
  int bits = r->w * 8;
  switch (r->op) {
  case VO_UMIN: return (1LL << bits) - 1;
  case VO_SMAX: return -(1LL << (bits - 1));
  case VO_SMIN: return (1LL << (bits - 1)) - 1;
  default:      return 0;
  }
}

// まとめる変数の、始めのベクトル
static IrInst *ir_vec_red_init(VecRed *r) {
  if (r->op == VO_ADD)
    return ir_vec_value(VO_ZERO, 4, NULL, NULL, NULL);
  if (r->w == 4)      // 変数の今の値から
    return ir_vec_value(VO_DUP, 4, ir_read_var(r->var, ir_cur), NULL, NULL);
  return ir_vec_value(VO_DUP, r->w, ir_const(ir_vec_identity(r)), NULL, NULL);
}

// 要素をまとめて 1 つの整数に
static IrInst *ir_vec_across(int op, int w, IrInst *v) {
  static const int across[] = {[VO_ADD] = VO_ADDV, [VO_SMAX] = VO_SMAXV, [VO_SMIN] = VO_SMINV,
                               [VO_UMAX] = VO_UMAXV, [VO_UMIN] = VO_UMINV};
  IrInst *in = ir_new(IR_VEC);
  in->imm = across[op];
  in->size = w;
  in->a = v;
  return ir_ext(ir_emit(in), w, ir_vec_op_signed(op));
}

// ループの後: まとめたものを変数に戻す
static void ir_vec_red_finish(VecRed *r, Obj *acc) {
  IrInst *x = ir_read_var(&acc[0], ir_cur);
  for (int k = 1; k < VEC_ACC; k++)
    x = ir_vec_value(r->op, r->w, x, ir_read_var(&acc[k], ir_cur), NULL);
  x = ir_vec_across(r->op, r->w, x);
  IrInst *old = ir_read_var(r->var, ir_cur);
  if (r->op == VO_ADD) {
    x = ir_bin(IR_ADD, old, x);
  } else if (r->w < 4) {      // 変数の始めの値とは、比べる型で比べる
    bool max = r->op == VO_SMAX || r->op == VO_UMAX;
    int op = max ? (r->cmp_signed ? VO_SMAX : VO_UMAX) : r->cmp_signed ? VO_SMIN : VO_UMIN;
    x = ir_vec_across(op, 4, ir_vec_value(op, 4, ir_vec_value(VO_DUP, 4, x, NULL, NULL),
                                          ir_vec_value(VO_DUP, 4, old, NULL, NULL), NULL));
  }
  ir_write_var(r->var, ir_cur, ir_normalize(x, r->var->ty));
}

// 計算の節 n の k 番目のベクトル
static IrInst *ir_vec_node(VecNode *n, IrInst *(*val)[VEC_MAX_VEC], int k) {
  IrInst **a = val[n->a];
  IrInst *in;
  switch (n->op) {
  case VO_UXTL:
  case VO_SXTL:
    return ir_vec_value(n->op + (k & 1 ? VO_UXTL2 - VO_UXTL : 0), n->w, a[k / 2], NULL, NULL);
  case VO_XTN:
    return ir_vec_value(VO_XTN, n->w, a[2 * k], a[2 * k + 1], NULL);
  case VO_SHRN:
    if (n->sh == n->w * 8)    // ちょうど上の半分
      return ir_vec_value(VO_XTN_HI, n->w, a[2 * k], a[2 * k + 1], NULL);
    in = ir_vec_value(VO_SHRN, n->w, a[2 * k], NULL, NULL);
    in->shift = n->sh;
    in = ir_vec_value(VO_SHRN2, n->w, a[2 * k + 1], NULL, in);
    in->shift = n->sh;
    return in;
  default:
    in = ir_vec_value(n->op, n->w, a[k], n->b < 0 ? NULL : val[n->b][k], n->c < 0 ? NULL : val[n->c][k]);
    in->shift = n->sh;
    return in;
  }
}

// 飛び飛びの読み出し r の k 番目のベクトル。仲間の並びを最初に読むときに、順ごとのベクトルを全部作る
static IrInst *ir_vec_load_strided(VecPlan *P, VecRef *r, IrInst *base, IrInst **got, int k) {
  VecGroup *G = &P->groups[r->group];
  IrInst **v = &got[(r->group * VEC_MAX_VEC + k) * 4];
  if (!v[0]) {
    IrInst *ld = ir_new(IR_VLD);
    ld->a = ir_vec_offset(base, G->lo + (int64_t)k * G->m * VEC_BYTES);
    ld->imm = G->m;
    ld->size = G->size;
    ld->fp = true;
    ld->fsz = VEC_BYTES;
    v[0] = ir_emit(ld);
    for (int i = 1; i < G->m; i++) {
      IrInst *x = ir_new(IR_VGET);
      x->a = ld;
      x->imm = i;
      x->fp = true;
      x->fsz = VEC_BYTES;
      v[i] = ir_emit(x);
    }
    ir_has_ld4 |= G->m == 4;
  }
  return v[(r->off - G->lo) / G->size];
}

// 飛び飛びの書き込み: 値を覚え、m 個そろったら書く
static void ir_vec_store_strided(VecPlan *P, VecRef *r, IrInst *base, IrInst **put, int *nput, int k, IrInst *val) {
  VecGroup *G = &P->groups[r->group];
  int n = r->group * VEC_MAX_VEC + k;
  put[n * 4 + (r->off - G->lo) / G->size] = val;
  if (++nput[n] < G->m)
    return;
  IrInst *st = ir_new(IR_VST);
  st->a = ir_vec_offset(base, G->lo + (int64_t)k * G->m * VEC_BYTES);
  st->size = G->size;
  st->nargs = G->m;
  st->args = &put[n * 4];
  ir_emit(st);
  ir_has_ld4 |= G->m == 4;
}

// ベクトルのループの 1 回分。ptr は仲間ごとの今の番地、iv は V の値、acc はまとめる変数
static void ir_vec_body(VecPlan *P, IrInst **ptr, IrInst **inv, IrInst **iv, Obj *acc) {
  Obj *lv = ir_alloc(sizeof(Obj) * VEC_MAX_LV * VEC_MAX_VEC);
  for (int i = 0; i < VEC_MAX_LV * VEC_MAX_VEC; i++)
    lv[i].ty = acc[P->nreds * VEC_ACC].ty;
  IrBlock *head = NULL;
  IrInst *(*val)[VEC_MAX_VEC] = ir_alloc(sizeof(*val) * P->nnodes);
  int ns = P->ngroups * VEC_MAX_VEC;
  IrInst **got = ir_alloc(sizeof(IrInst *) * ns * 4), **put = ir_alloc(sizeof(IrInst *) * ns * 4);
  int *nput = ir_alloc(sizeof(int) * ns);
  for (int s = 0; s < P->nsteps; s++) {
    VecStep *st = &P->steps[s];
    if (st->kind == VS_BEGIN) {
      ir_stmt(P->inner->ctrl.for_init);
      head = ir_new_block();
      ir_jump(head);
      ir_cur = head;
      continue;
    }
    if (st->kind == VS_END) {
      ir_expr(P->inner->ctrl.for_inc);
      IrBlock *out = ir_new_block();
      ir_cond(P->inner->ctrl.cond, head, out);
      ir_seal(head);
      ir_seal(out);
      ir_cur = out;
      continue;
    }
    VecNode *n = &P->nodes[st->node];
    int nv = (P->block * n->w / VEC_BYTES) >> n->pair;
    for (int k = 0; k < nv; k++) {
      IrInst **v = &val[st->node][k];
      if (st->kind == VS_SETLV) {
        ir_write_var(&lv[st->ref * VEC_MAX_VEC + k], ir_cur, *v);
      } else if (st->red >= 0) {
        Obj *o = &acc[st->red * VEC_ACC + k % VEC_ACC];
        ir_write_var(o, ir_cur, ir_vec_accum(&P->reds[st->red], st->sub, ir_read_var(o, ir_cur), *v));
      } else if (st->ref >= 0) {
        VecRef *r = &P->refs[st->ref];
        if (P->groups[r->group].m > 1) {
          ir_vec_store_strided(P, r, ptr[r->group], put, nput, k, *v);
          continue;
        }
        IrInst *in = ir_store(ir_vec_offset(ptr[r->group], r->off + k * VEC_BYTES), *v, r->ty);
        in->size = VEC_BYTES;
      } else if (n->kind == VN_INV) {
        *v = inv[st->node];
      } else if (n->kind == VN_LV) {
        *v = ir_read_var(&lv[n->ref * VEC_MAX_VEC + k], ir_cur);
      } else if (n->kind == VN_UNI) {
        *v = k ? val[st->node][0] : ir_vec_value(VO_DUP, n->w, ir_expr(n->inv), NULL, NULL);
      } else if (n->kind == VN_ZERO) {
        *v = inv[st->node];
      } else if (n->kind == VN_IV) {
        *v = iv[k];
      } else if (n->kind == VN_LOAD) {
        VecRef *r = &P->refs[n->ref];
        if (P->groups[r->group].inner)
          *v = ir_vec_load(ir_vec_offset(ir_addr(r->lv), k * VEC_BYTES), r->ty);
        else
          *v = P->groups[r->group].m > 1 ? ir_vec_load_strided(P, r, ptr[r->group], got, k)
                                         : ir_vec_load(ir_vec_offset(ptr[r->group], r->off + k * VEC_BYTES), r->ty);
      } else {
        *v = ir_vec_node(n, val, k);
      }
    }
  }
}

// ループ node（for_init は済んでいる）の前に、ベクトルのループを置く。扱えなければ何もしないで false
bool ir_vectorize(Node *node) {
  Node *cond = node->ctrl.cond, *inc = node->ctrl.for_inc;
  Obj *var;
  int64_t step;
  if (!cond || !inc || !node->ctrl.then || !ir_loop_step(inc, &var, &step) || step < 1 || step > 16 ||
      (var->ty->size != 4 && var->ty->size != 8) || var->ty->kind == TY_BITINT || ir_is_term(ir_cur->last))
    return false;
  VecPlan *P = ir_alloc(sizeof(VecPlan));
  P->var = var;
  P->outer = node;
  P->step = step;
  VecCond vc;
  // 条件の E は、本体が書き換える変数を集めた後（ir_vec_plan）に調べる
  if (!ir_vec_plan(P, node->ctrl.then) || !ir_vec_cond(P, cond, &vc) || !ir_vec_static_ok(P) || !ir_vec_nest_static_ok(P))
    return false;
  int64_t block = P->block;
  // 本体の中の変数の、終わった後の値は、スカラーのループの最後の 1 回が決める（1 回は残す）
  int64_t least = block + P->tail;
  IrInst *v0 = ir_read_var(var, ir_cur);
  int64_t e;
  if (v0->op == IR_CONST && is_const_expr(vc.bound, &e) && e - v0->imm + vc.incl <= (least - 1) * step)
    return false;     // 回数が少ないとわかっている

  if (!opt_vectorize)
    return true;      // ベクトル化しないときも、浮動小数点の積和は同じところでまとめる（答えが変わらないように）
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
  IrInst *c = ir_bin(IR_CMP, n, ir_const((least - 1) * step));     // 回数 = (n + step - 1) / step が least 以上
  c->cond = vc.wide ? CC_HI : CC_GT;
  IrBlock *pre = ir_new_block();
  ir_branch(c, pre, scalar);
  ir_seal(pre);
  ir_cur = pre;
  if (step > 1)
    n = ir_bin(IR_UDIV, ir_bin(IR_ADD, n, ir_const(step - 1)), ir_const(step));

  IrInst *base[VEC_MAX_GROUPS];
  ir_vec_check_trips(P, scalar);
  int first = 0;      // 進み具合を数える仲間
  for (int g = P->ngroups - 1; g >= 0; g--)
    if (!P->groups[g].inner) {
      base[g] = ir_addr(P->groups[g].lv);
      first = g;
    }
  ir_vec_check_overlap(P, base, n, scalar);
  ir_vec_check_invloads(P, base, n, scalar);
  ir_vec_check_nest(P, base, n, scalar);

  IrInst *inv[VEC_MAX_NODES];
  for (int i = 0; i < P->nnodes; i++)
    if (P->nodes[i].kind == VN_INV)
      inv[i] = ir_vec_value(VO_DUP, P->nodes[i].w, ir_expr(P->nodes[i].inv), NULL, NULL);
  for (int i = 0; i < P->nnodes; i++)
    if (P->nodes[i].kind == VN_ZERO)
      inv[i] = ir_vec_value(VO_ZERO, P->nodes[i].w, NULL, NULL, NULL);
  if (P->tail)
    n = ir_bin(IR_SUB, n, ir_const(1));
  IrInst *done = ir_bin(IR_AND, n, ir_const(-block));
  IrInst *end = ir_bin(IR_ADD, base[first], ir_bin(IR_MUL, done, ir_const(P->groups[first].lin.c)));

  Obj *pv = ir_alloc(sizeof(Obj) * P->ngroups);     // 仲間ごとの番地を進める変数
  for (int g = 0; g < P->ngroups; g++) {
    if (P->groups[g].inner)
      continue;
    pv[g].ty = ty_ulong;
    ir_write_var(&pv[g], ir_cur, base[g]);
  }
  Type *vty = ir_vec_ty();
  Obj *acc = ir_alloc(sizeof(Obj) * (P->nreds * VEC_ACC + 1));
  acc[P->nreds * VEC_ACC].ty = vty;
  for (int i = 0; i < P->nreds * VEC_ACC; i++) {
    acc[i].ty = vty;
    ir_write_var(&acc[i], ir_cur, ir_vec_red_init(&P->reds[i / VEC_ACC]));
  }
  // V の値: {V, V+1, V+2, V+3} から、1 回ごとに block を足す
  Obj *ivo = ir_alloc(sizeof(Obj));
  IrInst *four = NULL, *stepv = NULL;
  if (P->uses_iv) {
    four = ir_vec_value(VO_DUP, 4, ir_const(4 * step), NULL, NULL);
    stepv = ir_vec_value(VO_DUP, 4, ir_const(block * step), NULL, NULL);
    IrInst *x = ir_vec_value(VO_ADD, 4, ir_vec_value(VO_DUP, 4, vv, NULL, NULL),
                             ir_vec_value(VO_PAIR, 8, ir_const(step << 32), ir_const(3 * step << 32 | 2 * step), NULL), NULL);
    ivo->ty = vty;
    ir_write_var(ivo, ir_cur, x);
  }
  IrBlock *loop = ir_new_block(), *out = ir_new_block();
  ir_jump(loop);
  ir_cur = loop;
  IrInst *ptr[VEC_MAX_GROUPS];
  for (int g = 0; g < P->ngroups; g++)
    ptr[g] = P->groups[g].inner ? NULL : ir_read_var(&pv[g], ir_cur);
  IrInst *iv[VEC_MAX_VEC] = {0};
  if (P->uses_iv) {
    iv[0] = ir_read_var(ivo, ir_cur);
    for (int k = 1; k < block / 4; k++)
      iv[k] = ir_vec_value(VO_ADD, 4, iv[k - 1], four, NULL);
    ir_write_var(ivo, ir_cur, ir_vec_value(VO_ADD, 4, iv[0], stepv, NULL));
  }
  ir_vec_body(P, ptr, inv, iv, acc);
  if (P->inner)       // 内側の番地は V そのものから計算する
    ir_write_var(var, ir_cur, ir_normalize(ir_bin(IR_ADD, ir_read_var(var, ir_cur), ir_const(block * step)), var->ty));
  for (int g = 0; g < P->ngroups; g++)
    if (!P->groups[g].inner)
      ir_write_var(&pv[g], ir_cur, ir_bin(IR_ADD, ptr[g], ir_const(block * P->groups[g].lin.c)));
  c = ir_bin(IR_CMP, ir_read_var(&pv[first], ir_cur), end);
  c->cond = CC_NE;
  ir_branch(c, loop, out);
  ir_seal(loop);
  ir_seal(out);
  ir_cur = out;
  for (int i = 0; i < P->nreds; i++)
    ir_vec_red_finish(&P->reds[i], &acc[i * VEC_ACC]);
  ir_write_var(var, ir_cur, ir_cast(ir_bin(IR_ADD, vv, ir_bin(IR_MUL, done, ir_const(step))), ty_long, var->ty));
  ir_jump(scalar);
  ir_seal(scalar);
  ir_cur = scalar;
  ir_dup_range(mark, ir_nvals);   // インライン展開の大きさには数えない
  return true;
}
