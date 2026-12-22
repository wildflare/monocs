// 中間表現: switch（二分探索・表引き・ビットの表）

#include "ir_int.h"

typedef struct {
  int64_t lo, hi;
  IrBlock *target;
} IrCase;

TLS static bool ir_case_unsigned;

static int ir_case_cmp(const void *x, const void *y) {
  const IrCase *a = x, *b = y;
  if (ir_case_unsigned)
    return (uint64_t)a->lo < (uint64_t)b->lo ? -1 : (uint64_t)a->lo > (uint64_t)b->lo;
  return a->lo < b->lo ? -1 : a->lo > b->lo;
}

// case の範囲 cs[0..n) を、今のブロックから振り分ける。どれにも合わなければ def へ。
// 多いときは二分探索（真ん中の範囲の下端より小さいかで左右に分ける）、少なければ順に比べる
// （2026-11-16。前はいつも順に比べていて、case が 50 個なら平均 25 回比べていた。GCC は表引きか二分探索）
#define IR_SWITCH_LINEAR 4

static void ir_switch_tree(IrInst *v, IrCase *cs, int n, IrBlock *def) {
  if (n > IR_SWITCH_LINEAR) {
    int mid = n / 2;
    IrBlock *left = ir_new_block(), *right = ir_new_block();
    IrInst *c = ir_bin(IR_CMP, v, ir_const(cs[mid].lo));
    c->cond = ir_case_unsigned ? CC_LO : CC_LT;
    ir_branch(c, left, right);
    ir_seal(left);
    ir_seal(right);
    ir_cur = left;
    ir_switch_tree(v, cs, mid, def);
    ir_cur = right;
    ir_switch_tree(v, cs + mid, n - mid, def);
    return;
  }
  // 振り分け: case の範囲ごとに比べる（範囲は (v - lo) を符号なしで hi - lo 以下か）
  for (int i = 0; i < n; i++) {
    IrBlock *next = ir_new_block();
    int64_t lo = cs[i].lo, hi = cs[i].hi;
    IrInst *c;
    if (lo == hi) {
      c = ir_bin(IR_CMP, v, ir_const(lo));
      c->cond = CC_EQ;
    } else {
      c = ir_bin(IR_CMP, ir_bin(IR_SUB, v, ir_const(lo)), ir_const((int64_t)((uint64_t)hi - (uint64_t)lo)));
      c->cond = CC_LS;
    }
    ir_branch(c, cs[i].target, next);
    ir_seal(next);
    ir_cur = next;
  }
  ir_jump(def);
}

// 表引き（2026-11-27）: case の範囲が IR_SWTAB_MIN 個以上で、下端から上端までの値の数が、case の値の数の
// IR_SWTAB_DENSITY 倍まで（で IR_SWTAB_MAX まで）なら、(v - 下端) を符号なしで幅と比べて外れたら def へ、
// 中なら表で飛ぶ。二分探索では、case が 50 個なら比べと分岐が 6 回ほど（GCC も密なら表引き）
#define IR_SWTAB_MIN 6
#define IR_SWTAB_DENSITY 3
#define IR_SWTAB_MAX 4096

static bool ir_switch_table(IrInst *v, IrCase *cs, int n, IrBlock *def) {
  if (n < IR_SWTAB_MIN)
    return false;
  uint64_t lo = (uint64_t)cs[0].lo, range = (uint64_t)cs[n - 1].hi - lo;   // cs は下端の順
  uint64_t nvals = 0;
  for (int i = 0; i < n; i++)
    nvals += (uint64_t)cs[i].hi - (uint64_t)cs[i].lo + 1;
  if (range >= IR_SWTAB_MAX || range + 1 > IR_SWTAB_DENSITY * nvals)
    return false;
  IrInst *idx = lo ? ir_bin(IR_SUB, v, ir_const((int64_t)lo)) : v;
  IrInst *c = ir_bin(IR_CMP, idx, ir_const((int64_t)range));
  c->cond = CC_HI;
  IrBlock *d = ir_new_block();
  ir_branch(c, def, d);
  ir_seal(d);
  ir_cur = d;
  IrInst *br = ir_new(IR_SWTAB);
  br->a = idx;
  br->nswtab = (int)range + 1;
  br->swtab = ir_alloc(sizeof(int) * br->nswtab);
  ir_append(d, br);
  // 行き先ごとの入口のブロック（同じ行き先は 1 つ。最初の 1 つは def）
  IrBlock **targets = ir_alloc(sizeof(IrBlock *) * (n + 1));
  int nt = 0;
  targets[nt++] = def;
  for (int i = 0; i < br->nswtab; i++)
    br->swtab[i] = 0;
  for (int i = 0; i < n; i++) {
    int k = 0;
    while (k < nt && targets[k] != cs[i].target)
      k++;
    if (k == nt)
      targets[nt++] = cs[i].target;
    for (uint64_t x = (uint64_t)cs[i].lo - lo; x <= (uint64_t)cs[i].hi - lo; x++)
      br->swtab[x] = k;
  }
  for (int k = 0; k < nt; k++) {
    IrBlock *e = ir_new_block();
    ir_add_succ(d, e);
    e->sealed = true;
    ir_cur = e;
    ir_jump(targets[k]);
  }
  return true;
}

// ビットの表（2026-11-27。GCC の bit test と同じ考え方）: 行き先が IR_SWBITS_TARGETS（3）個まで、下端から上端までが
// 64 個まで、case の値が IR_SWBITS_MIN（4）個以上なら、(v - 下端) を符号なしで幅と比べて外れたら def へ、中なら
// 行き先ごとに「その行き先になる値のビットを立てた定数」を (定数 >> idx) & 1 で調べる（tbz・tbnz になる。
// ir_tbz_bit）。`case A: case B: … return x;` のように値が散らばって表引き（密でない）にならない switch のため
#define IR_SWBITS_TARGETS 3
#define IR_SWBITS_MIN 4

static bool ir_switch_bits(IrInst *v, IrCase *cs, int n, IrBlock *def) {
  if (n < 1)
    return false;
  // いちばん小さい下端・大きい上端（case が少ないときは並べていないので、並びに頼らない）
  int64_t mn = cs[0].lo, mx = cs[0].hi;
  for (int i = 1; i < n; i++) {
    if (ir_case_unsigned ? (uint64_t)cs[i].lo < (uint64_t)mn : cs[i].lo < mn)
      mn = cs[i].lo;
    if (ir_case_unsigned ? (uint64_t)cs[i].hi > (uint64_t)mx : cs[i].hi > mx)
      mx = cs[i].hi;
  }
  uint64_t lo = (uint64_t)mn, range = (uint64_t)mx - lo;
  if (range >= 64)
    return false;
  IrBlock *targets[IR_SWBITS_TARGETS];
  uint64_t masks[IR_SWBITS_TARGETS] = {0};
  int nt = 0;
  uint64_t nvals = 0;
  for (int i = 0; i < n; i++) {
    int k = 0;
    while (k < nt && targets[k] != cs[i].target)
      k++;
    if (k == nt) {
      if (nt == IR_SWBITS_TARGETS)
        return false;
      targets[nt++] = cs[i].target;
    }
    for (uint64_t x = (uint64_t)cs[i].lo - lo; x <= (uint64_t)cs[i].hi - lo; x++)
      masks[k] |= 1ULL << x;
    nvals += (uint64_t)cs[i].hi - (uint64_t)cs[i].lo + 1;
  }
  if (nvals < IR_SWBITS_MIN)
    return false;
  IrInst *idx = lo ? ir_bin(IR_SUB, v, ir_const((int64_t)lo)) : v;
  IrInst *c = ir_bin(IR_CMP, idx, ir_const((int64_t)range));
  c->cond = CC_HI;
  IrBlock *in = ir_new_block();
  ir_branch(c, def, in);
  ir_seal(in);
  ir_cur = in;
  for (int k = 0; k < nt; k++) {
    IrBlock *next = ir_new_block();
    IrInst *bit = ir_bin(IR_AND, ir_bin(IR_SHR, ir_const((int64_t)masks[k]), idx), ir_const(1));
    ir_branch(bit, targets[k], next);
    ir_seal(next);
    ir_cur = next;
  }
  ir_jump(def);
  return true;
}

void ir_switch(Node *node) {
  Type *ty = node->ctrl.cond->ty;
  if (!ir_scalar_ty(ty))
    ir_unsupported();
  IrInst *v = ir_expr(node->ctrl.cond);
  IrBlock *brk = ir_new_block();
  int n = 0;
  for (CaseRange *cr = node->ctrl.sw_cases; cr; cr = cr->next)
    n++;
  IrCase *cs = ir_alloc(sizeof(IrCase) * (n + 1));
  n = 0;
  for (CaseRange *cr = node->ctrl.sw_cases; cr; cr = cr->next) {
    if (cr->label == node->ctrl.sw_default)
      continue;
    cs[n++] = (IrCase){eval_sign_extend(ty, cr->lo), eval_sign_extend(ty, cr->hi), ir_label_block(cr->label)};
  }
  IrBlock *def = node->ctrl.sw_default ? ir_label_block(node->ctrl.sw_default) : brk;
  ir_case_unsigned = ty->is_unsigned || ty->kind == TY_PTR;
  if (n > IR_SWITCH_LINEAR) {
    // 範囲は重ならない（同じ値の case はコンパイルのエラー）。下端の順に並べる
    qsort(cs, n, sizeof(IrCase), ir_case_cmp);
  }
  if (!ir_switch_bits(v, cs, n, def) && !ir_switch_table(v, cs, n, def))
    ir_switch_tree(v, cs, n, def);
  ir_cur = ir_new_block(); // 本体の先頭（最初の case の前）には来ない
  ir_cur->sealed = true;
  ir_push_loop(node, brk, NULL);
  ir_stmt(node->ctrl.then);
  ir_nloops--;
  ir_jump(brk);
  ir_seal(brk);
  ir_cur = brk;
}
