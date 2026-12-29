// 中間表現: 写しでつながる値を 1 つの変数にまとめて、レジスタを割り当て直す（2026-12-29）

#include "ir_int.h"

// SSA を抜けると、1 つの変数が、合流ごとの値（ループの頭、switch の後など）と、その間の写しに分かれる。レジスタが足りて
// いれば、写しの両側はたいてい同じレジスタになって消える（hint）が、足りないと片方だけがスタックに逃げ、道ごとに写しが残る。
// 命令を順に解釈する大きなループ（SQLite の sqlite3VdbeExec・jq の jq_next など）では、case の終わりごとに、変えてもいない
// 変数を 6 個ほど読んで写し、写す先にも退避の要るレジスタを 6 本使っていた。
//
// 値を逃がした関数だけ、生きている間の重ならない写しの両側を 1 つの区間にまとめて線形走査をやり直し、読み書きと写しの
// 見積もりが良くなったときだけ採る。中間表現は変えない（まとめた値には、同じレジスタか同じ場所が付く）

typedef struct {
  int *web;         // 番号 → まとめた相手（代表は自分）
  int **rng, *nrng; // 番号 → 元の区間
  IrInst **hint;
  bool *cross;
} IrWebs;

static int ir_web(IrWebs *w, int i) {
  while (w->web[i] != i)
    i = w->web[i] = w->web[w->web[i]];
  return i;
}

static bool ir_can_join(IrInst *v) {
  if (!v || v->id >= ir_nvals || !v->nrng || v->fsz == VEC_FSZ || v->op == IR_CONST || v->op == IR_FCONST || v->op == IR_UNDEF ||
      v->op == IR_PARAM || v->op == IR_X1 || ir_page_addr(v) || !(ir_needs_reg(v) || v->op == IR_PHI))
    return false;
  return !(v->op == IR_CALL && v->next && v->next->op == IR_X1);    // 結果を x1 に置けない印は、代表の値にしか見ない（ir_scan_free）
}

static bool ir_rng_overlap(IrInst *a, IrInst *b) {
  for (int i = 0, j = 0; i < a->nrng && j < b->nrng;) {
    int *x = a->rng + 2 * i, *y = b->rng + 2 * j;
    if (MAX(x[0], y[0]) < MIN(x[1], y[1]))
      return true;
    if (x[1] <= y[1])
      i++;
    else
      j++;
  }
  return false;
}

// b の区間を a に入れる（前から順のまま。つながるものは 1 つに）
static void ir_rng_merge(IrInst *a, IrInst *b) {
  int *r = ir_alloc_nz(sizeof(int) * 2 * (a->nrng + b->nrng));
  int n = 0;
  for (int i = 0, j = 0; i < a->nrng || j < b->nrng;) {
    bool first = j == b->nrng || (i < a->nrng && a->rng[2 * i] < b->rng[2 * j]);
    int *x = first ? a->rng + 2 * i++ : b->rng + 2 * j++;
    if (n && r[2 * n - 1] == x[0]) {
      r[2 * n - 1] = x[1];
      continue;
    }
    r[2 * n] = x[0];
    r[2 * n + 1] = x[1];
    n++;
  }
  a->rng = r;
  a->nrng = n;
  a->start = r[0];
  a->end = r[2 * n - 1];
}

// 逃がした値の読み書きと、残った写しの数（ループ 1 つごとに 8 倍）
static int64_t ir_alloc_cost(int *depth, bool *copies) {
  int64_t cost = 0;
  for (int i = 0; i < ir_norder; i++) {
    int64_t f = depth ? 1LL << 3 * MIN(depth[i], 4) : 1;
    for (IrInst *in = ir_order[i]->first; in; in = in->next) {
      if (in->op == IR_PHI)
        continue;
      if (in->spill)
        cost += f;
      if (in->op == IR_COPY) {
        if (!ir_emits_nothing(in)) {
          int nmem = (in->a->spill != 0) + (in->b && in->b->spill != 0);
          cost += f * (1 + nmem);
          *copies |= nmem > 0 || f > 1;
        }
        continue;
      }
      IrInst *ops[3] = {in->a, in->b, in->c};
      for (int k = 0; k < 3; k++)
        cost += ops[k] && ops[k]->spill ? f : 0;
      for (int k = 0; k < in->nargs; k++)
        cost += in->args[k] && in->args[k]->spill ? f : 0;
    }
  }
  return cost;
}

typedef struct {
  int8_t *reg;
  int *spill;
  bool used[64];
  int frame;
} IrAssign;

static void ir_assign_save(IrAssign *s) {
  s->reg = ir_alloc_nz(ir_nvals + 1);
  s->spill = ir_alloc_nz(sizeof(int) * (ir_nvals + 1));
  for (int i = 0; i < ir_nvals; i++)
    if (ir_vals[i]) {
      s->reg[i] = ir_vals[i]->reg;
      s->spill[i] = ir_vals[i]->spill;
    }
  memcpy(s->used, ir_reg_used, sizeof(s->used));
  s->frame = ir_frame;
}

static void ir_assign_restore(IrAssign *s) {
  for (int i = 0; i < ir_nvals; i++)
    if (ir_vals[i]) {
      ir_vals[i]->reg = s->reg[i];
      ir_vals[i]->spill = s->spill[i];
    }
  memcpy(ir_reg_used, s->used, sizeof(s->used));
  ir_frame = s->frame;
}

// 写しの両側をまとめる。1 つもなければ false
static bool ir_join_copies(IrWebs *w, int *depth) {
  bool any = false;
  for (int d = 4; d >= 0; d--)      // 深いループの写しから
    for (int i = 0; i < ir_norder; i++) {
      if ((depth ? MIN(depth[i], 4) : 0) != d)
        continue;
      for (IrInst *in = ir_order[i]->first; in; in = in->next) {
        IrInst *dst = in->b ? in->b : in, *src = in->a;
        if (in->op != IR_COPY || !ir_can_join(dst) || !ir_can_join(src) || dst->fp != src->fp || (dst->fp && dst->fsz != src->fsz))
          continue;
        IrInst *a = ir_vals[ir_web(w, dst->id)], *b = ir_vals[ir_web(w, src->id)];
        if (a == b || ir_rng_overlap(a, b))
          continue;
        ir_rng_merge(a, b);
        a->cross_call |= b->cross_call;
        w->web[b->id] = a->id;
        any = true;
      }
    }
  return any;
}

void ir_allocate(void) {
  int frame = ir_frame;
  int *depth = ir_loop_depths();
  int64_t *wt = ir_spill_weights(depth);
  ir_linear_scan(NULL, depth, wt);
  if (ir_frame == frame)    // 逃がした値がない（ほとんどの関数。ここから先の手間をかけない）
    return;
  if (!depth)
    return;
  bool copies = false;
  int64_t cost = ir_alloc_cost(depth, &copies);
  if (!copies)      // 逃がした値の写しも、ループの中の写しもなければ、まとめても減らない
    return;
  IrAssign first;
  int n = ir_nvals;
  IrWebs w = {ir_alloc_nz(sizeof(int) * (n + 1)), ir_alloc_nz(sizeof(int *) * (n + 1)), ir_alloc_nz(sizeof(int) * (n + 1)),
              ir_alloc_nz(sizeof(IrInst *) * (n + 1)), ir_alloc_nz(n + 1)};
  for (int i = 0; i < n; i++) {
    w.web[i] = i;
    IrInst *v = ir_vals[i];
    if (!v)
      continue;
    w.rng[i] = v->rng;
    w.nrng[i] = v->nrng;
    w.hint[i] = v->hint;
    w.cross[i] = v->cross_call;
  }
  ir_assign_save(&first);
  if (ir_join_copies(&w, depth)) {
    for (int i = 0; i < n; i++)
      ir_web(&w, i);
    for (int i = 0; i < n; i++)
      while (w.web[i] != w.web[w.web[i]])
        w.web[i] = w.web[w.web[i]];
    for (int i = 0; i < n; i++)       // 割り当てる前に戻す
      if (ir_vals[i])
        ir_vals[i]->reg = ir_vals[i]->spill = 0;
    memset(ir_reg_used, 0, sizeof(ir_reg_used));
    ir_frame = frame;
    ir_linear_scan(w.web, depth, wt);
    for (int i = 0; i < n; i++)
      if (ir_vals[i] && w.web[i] != i) {
        ir_vals[i]->reg = ir_vals[w.web[i]]->reg;
        ir_vals[i]->spill = ir_vals[w.web[i]]->spill;
      }
    if (ir_alloc_cost(depth, &copies) >= cost)
      ir_assign_restore(&first);
  }
  for (int i = 0; i < n; i++) {     // 区間は元に戻す（この後の段が、値ごとの始まりと終わりを見る）
    IrInst *v = ir_vals[i];
    if (!v)
      continue;
    v->rng = w.rng[i];
    v->nrng = w.nrng[i];
    v->hint = w.hint[i];
    v->cross_call = w.cross[i];
    if (v->nrng) {
      v->start = v->rng[0];
      v->end = v->rng[2 * v->nrng - 1];
    }
  }
}
