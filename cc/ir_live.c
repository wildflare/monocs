// 中間表現: 生存の解析と生存区間

#include "ir_int.h"

//
// 生存区間と線形走査
//
static bool ir_defines(IrInst *in) {
  switch (in->op) {
  case IR_STORE:
  case IR_BR:
  case IR_CBR:
  case IR_INDBR:
  case IR_SWTAB:
  case IR_RET:
  case IR_UNREACH:
  case IR_PHI:
  case IR_MEMZERO:
  case IR_MEMCPY:
  case IR_VST:
  case IR_PARAM_STRUCT:
  case IR_ASM:
    return false;
  case IR_COPY:
    return !in->b; // 書き込む先があるコピーは、その先を定義する
  case IR_CALL:
    return in->size != 0;
  default:
    return true;
  }
}

static void ir_set_bit(uint64_t *s, int i) { s[i / 64] |= 1ULL << (i % 64); }

static bool ir_get_bit(uint64_t *s, int i) { return (s[i / 64] >> (i % 64)) & 1; }

TLS IrInst **ir_vals; // 番号 → 値
TLS IrBlock **ir_order;
TLS int ir_norder;
TLS bool *ir_fused; // 番号 → 条件分岐とまとめた比較

// 値が使われる・定義される場所を、ブロックの集合 use と def に記録する
// 集合に初めて入れた値の番号を並べる（ir_liveness が、使った所だけ集合を 0 に戻す。2026-12-18。前はブロックごとに
// 値の数の幅の集合を 0 にしてから全部の語をたどっていて、ブロックの数 × 値の数だった）
typedef struct {
  uint64_t *set;
  int *ids;
  int n;
} IrBitList;

static void ir_bitlist_add(IrBitList *l, int i) {
  uint64_t bit = 1ULL << (i % 64);
  if (!(l->set[i / 64] & bit)) {
    l->set[i / 64] |= bit;
    l->ids[l->n++] = i;
  }
}

static void ir_bitlist_clear(IrBitList *l) {
  for (int k = 0; k < l->n; k++)
    l->set[l->ids[k] / 64] = 0;
  l->n = 0;
}

static void ir_block_use_def(IrBlock *bb, IrBitList *use, IrBitList *def) {
  for (IrInst *in = bb->first; in; in = in->next) {
    IrInst *ops[3] = {in->a, in->op == IR_COPY ? NULL : in->b, NULL};
    for (int i = 0; i < 2; i++) {
      IrInst *v = ops[i];
      if (ir_needs_reg(v) && !ir_get_bit(def->set, v->id))
        ir_bitlist_add(use, v->id);
    }
    if (in->c && ir_needs_reg(in->c) && !ir_get_bit(def->set, in->c->id))
      ir_bitlist_add(use, in->c->id);
    if (in->op != IR_PHI)
      for (int i = 0; i < in->nargs; i++)
        if (ir_needs_reg(in->args[i]) && !ir_get_bit(def->set, in->args[i]->id))
          ir_bitlist_add(use, in->args[i]->id);
    if (in->op == IR_COPY && in->b)
      ir_bitlist_add(def, in->b->id);
    else if (ir_defines(in))
      ir_bitlist_add(def, in->id);
  }
}

// ブロックをまたいで生きうる値（どこかのブロックの use に入るもの）だけに、値の番号の順に詰めた番号を付け、
// 生存の集合はその幅で持つ（ir_live_ids[詰めた番号] = 値の番号）。集合に入るのは use に入る値だけなので
// （live_in = use ∪ (live_out − def)、live_out = 後ろの live_in の和）、結果は値の番号の幅で持つときと同じ。
// 前はブロックごとに 4 つの集合を値の数の幅で持ち、vim の nfa_emit_equi_class（10,540 ブロック、47,278 個の値）で
// 240MB を使い、Monocs のヒープが尽きた（2026-11-20）
TLS int *ir_live_ids;
TLS int ir_nlive;

void ir_liveness(void) {
  int words = IR_SET_WORDS(ir_nvals);
  IrBitList u = {ir_alloc(8 * words), ir_alloc_nz(sizeof(int) * (ir_nvals + 1)), 0};
  IrBitList d = {ir_alloc(8 * words), ir_alloc_nz(sizeof(int) * (ir_nvals + 1)), 0};
  int *map = ir_alloc(sizeof(int) * (ir_nvals + 1));
  // 1 回目: use に入る値を選ぶ
  for (int i = 0; i < ir_norder; i++) {
    ir_block_use_def(ir_order[i], &u, &d);
    for (int k = 0; k < u.n; k++)
      map[u.ids[k]] = 1;
    ir_bitlist_clear(&u);
    ir_bitlist_clear(&d);
  }
  ir_live_ids = ir_alloc(sizeof(int) * (ir_nvals + 1));
  ir_nlive = 0;
  for (int v = 0; v < ir_nvals; v++)
    map[v] = map[v] ? (ir_live_ids[ir_nlive] = v, ir_nlive++) : -1;
  // 2 回目: 詰めた番号の集合を作る
  int cw = IR_SET_WORDS(ir_nlive);
  uint64_t **use = ir_alloc(sizeof(uint64_t *) * ir_nblocks);
  uint64_t **def = ir_alloc(sizeof(uint64_t *) * ir_nblocks);
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i];
    use[bb->id] = ir_alloc(8 * cw);
    def[bb->id] = ir_alloc(8 * cw);
    bb->live_in = ir_alloc(8 * cw);
    bb->live_out = ir_alloc(8 * cw);
    ir_block_use_def(bb, &u, &d);
    for (int k = 0; k < u.n; k++)
      ir_set_bit(use[bb->id], map[u.ids[k]]);
    for (int k = 0; k < d.n; k++) {
      int c = map[d.ids[k]];
      if (c >= 0)
        ir_set_bit(def[bb->id], c);
    }
    ir_bitlist_clear(&u);
    ir_bitlist_clear(&d);
  }
  for (bool changed = true; changed;) {
    changed = false;
    for (int i = ir_norder - 1; i >= 0; i--) {
      IrBlock *bb = ir_order[i];
      for (int w = 0; w < cw; w++) {
        uint64_t out = 0;
        for (int s = 0; s < bb->nsucc; s++)
          out |= bb->succ[s]->live_in[w];
        uint64_t in = use[bb->id][w] | (out & ~def[bb->id][w]);
        if (out != bb->live_out[w] || in != bb->live_in[w]) {
          bb->live_out[w] = out;
          bb->live_in[w] = in;
          changed = true;
        }
      }
    }
  }
}

// 作る間（ir_intervals）は区間を逆の順（いちばん前の区間が最後）に持ち、最後に並べ直す（2026-11-16。
// 前は先頭に足すたびに全体をずらしていた）
static void ir_add_range(IrInst *v, int from, int to) {
  // 後ろから作るので、先頭に足すか、先頭とつなげる
  if (v->nrng) {
    int *f = v->rng + 2 * (v->nrng - 1);
    if (to >= f[0]) {
      if (from < f[0])
        f[0] = from;
      if (to > f[1])
        f[1] = to;
      return;
    }
  }
  v->rng = ir_grow(v->rng, &v->caprng, (v->nrng + 1) * 2, sizeof(int));
  v->rng[2 * v->nrng] = from;
  v->rng[2 * v->nrng + 1] = to;
  v->nrng++;
}

static void ir_set_from(IrInst *v, int pos) {
  if (!v->nrng) {
    ir_add_range(v, pos, pos + 1); // 定義だけで使われない
    return;
  }
  v->rng[2 * (v->nrng - 1)] = pos;
}

// 線形化した位置と生存区間（Wimmer and Franz, "Linear Scan Register Allocation on SSA Form" の BuildIntervals）
void ir_intervals(void) {
  for (int i = 0; i < ir_nvals; i++)
    if (ir_vals[i]) {
      ir_vals[i]->nrng = 0;
      ir_vals[i]->cross_call = false;
    }
  int pos = 0;
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i];
    bb->start = pos;
    for (IrInst *in = bb->first; in; in = in->next) {
      pos += 2;
      in->pos = pos;
    }
    pos += 2;
    bb->end = pos;
  }
  int words = IR_SET_WORDS(ir_nlive);    // live_out は詰めた番号（ir_liveness）
  for (int i = ir_norder - 1; i >= 0; i--) {
    IrBlock *bb = ir_order[i];
    for (int w = 0; w < words; w++)
      for (uint64_t m = bb->live_out[w]; m; m &= m - 1) {
        int id = ir_live_ids[w * 64 + ir_ctz(m)];
        if (id < ir_nvals && ir_vals[id])
          ir_add_range(ir_vals[id], bb->start, bb->end);
      }
    for (IrInst *in = bb->last; in; in = in->prev) {
      if (in->op == IR_COPY && in->b) {
        if (ir_needs_reg(in->b) || in->b->op == IR_PHI)
          ir_set_from(in->b, in->pos);
      } else if (ir_defines(in) && ir_needs_reg(in)) {
        ir_set_from(in, in->pos);
      }
      if (in->op == IR_PHI)
        continue;
      IrInst *ops[3] = {in->a, in->op == IR_COPY ? NULL : in->b, in->c};
      for (int j = 0; j < 3; j++)
        if (ir_needs_reg(ops[j]))
          ir_add_range(ops[j], bb->start, in->pos);
      for (int j = 0; j < in->nargs; j++)
        if (ir_needs_reg(in->args[j]))
          ir_add_range(in->args[j], bb->start, in->pos);
    }
  }
  // 区間を前から順に並べ直す
  for (int i = 0; i < ir_nvals; i++) {
    IrInst *v = ir_vals[i];
    if (!v)
      continue;
    for (int a = 0, b = v->nrng - 1; a < b; a++, b--) {
      int f = v->rng[2 * a], t = v->rng[2 * a + 1];
      v->rng[2 * a] = v->rng[2 * b];
      v->rng[2 * a + 1] = v->rng[2 * b + 1];
      v->rng[2 * b] = f;
      v->rng[2 * b + 1] = t;
    }
  }
  // 関数の呼び出しをまたぐか（呼び出しの前から後まで生きている）。呼び出しの位置を並べて二分探索する
  int ncalls = 0;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_CALL || (in->op == IR_FSQRT && !in->sqrt_nonneg))
        ncalls++;
  if (ncalls) {
    int *calls = ir_alloc(sizeof(int) * ncalls);
    int k = 0;
    for (int i = 0; i < ir_norder; i++)
      for (IrInst *in = ir_order[i]->first; in; in = in->next)
        if (in->op == IR_CALL || (in->op == IR_FSQRT && !in->sqrt_nonneg))
          calls[k++] = in->pos; // 位置は昇順に並んでいる
    for (int v = 0; v < ir_nvals; v++) {
      IrInst *x = ir_vals[v];
      if (!x)
        continue;
      for (int r = 0; r < x->nrng && !x->cross_call; r++) {
        int from = x->rng[2 * r], to = x->rng[2 * r + 1];
        // from より大きい最初の呼び出しが to より前にあるか
        int lo = 0, hi = ncalls;
        while (lo < hi) {
          int mid = (lo + hi) / 2;
          if (calls[mid] <= from)
            lo = mid + 1;
          else
            hi = mid;
        }
        if (lo < ncalls && calls[lo] < to)
          x->cross_call = true;
      }
    }
  }
  for (int i = 0; i < ir_nvals; i++) {
    IrInst *v = ir_vals[i];
    if (v && v->nrng) {
      v->start = v->rng[0];
      v->end = v->rng[2 * v->nrng - 1];
    }
  }
}

// pos は呼ぶたびに同じか後ろ（ir_linear_scan の位置）。終わった区間は rcur で飛ばす（2026-11-16）
bool ir_covers(IrInst *v, int pos) {
  int r = v->rcur;
  while (r < v->nrng && v->rng[2 * r + 1] <= pos)
    r++;
  v->rcur = r;
  for (; r < v->nrng; r++)
    if (v->rng[2 * r] <= pos && pos < v->rng[2 * r + 1])
      return true;
  return false;
}

// cur と v が重なる最初の位置（重ならなければ -1）。v の終わった区間（cur の始まりより前）は飛ばす
int ir_next_intersection(IrInst *v, IrInst *cur) {
  int i = v->rcur, j = 0;
  while (i < v->nrng && j < cur->nrng) {
    int a0 = v->rng[2 * i], a1 = v->rng[2 * i + 1];
    int b0 = cur->rng[2 * j], b1 = cur->rng[2 * j + 1];
    int lo = a0 > b0 ? a0 : b0, hi = a1 < b1 ? a1 : b1;
    if (lo < hi)
      return lo;
    if (a1 <= b1)
      i++;
    else
      j++;
  }
  return -1;
}
