// 中間表現: 線形走査のレジスタ割り当て

#include "ir_int.h"

#define IR_REUSE_GAP 24  // 空いてからこれだけの位置（およそ 12 命令）たったレジスタは、すぐ使ってよい

// 割り当てるレジスタ（呼び出し元保存を先に試す）
// 浮動小数点のレジスタは 32 + 番号（v16〜v29 は呼び出し元保存、v8〜v15 は呼び出し先保存（下位 64 ビット）。
// v0〜v7 は引数・戻り値、v30・v31 は作業用）
static const int ir_alloc_order[] = {9, 10, 11, 12, 13, 14, 15, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28};

#define IR_NREGS 17

static const int ir_alloc_order_low[] = {9, 10, 11, 12, 13, 14, 15, 1, 2, 3, 4, 5, 6, 7, IR_X0,
                                         19, 20, 21, 22, 23, 24, 25, 26, 27, 28};

#define IR_NREGS_LOW 25

// v29 も作業用（積和演算の 3 つ目の引数を読むため）
static const int ir_falloc_order[] = {48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60,
                                      40, 41, 42, 43, 44, 45, 46, 47};

#define IR_NFREGS 21

// v0〜v7 も使うとき（ir_low_fp_ok。2026-12-28）
static const int ir_falloc_order_low[] = {48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 39, 38, 37, 36, 35, 34, 33, 32,
                                          40, 41, 42, 43, 44, 45, 46, 47};

#define IR_NFREGS_LOW 29

// 割り当てるレジスタの組（1: 整数 ir_alloc_order、2: 浮動小数点 ir_falloc_order）
static const uint8_t ir_order_tab[64] = {
  [1] = 1, [2] = 1, [3] = 1, [4] = 1, [5] = 1, [6] = 1, [7] = 1,
  [9] = 1, [10] = 1, [11] = 1, [12] = 1, [13] = 1, [14] = 1, [15] = 1,
  [19] = 1, [20] = 1, [21] = 1, [22] = 1, [23] = 1, [24] = 1, [25] = 1, [26] = 1, [27] = 1, [28] = 1,
  [32] = 2, [33] = 2, [34] = 2, [35] = 2, [36] = 2, [37] = 2, [38] = 2, [39] = 2,
  [40] = 2, [41] = 2, [42] = 2, [43] = 2, [44] = 2, [45] = 2, [46] = 2, [47] = 2,
  [48] = 2, [49] = 2, [50] = 2, [51] = 2, [52] = 2, [53] = 2, [54] = 2, [55] = 2, [56] = 2, [57] = 2,
  [58] = 2, [59] = 2, [60] = 2, [IR_X0] = 1,
};

// ir_is_callee_reg の表（x19〜x28・v8〜v15）
static const bool ir_callee_tab[64] = {
  [19] = 1, [20] = 1, [21] = 1, [22] = 1, [23] = 1, [24] = 1, [25] = 1, [26] = 1, [27] = 1, [28] = 1,
  [40] = 1, [41] = 1, [42] = 1, [43] = 1, [44] = 1, [45] = 1, [46] = 1, [47] = 1,
};

// a を逃がすほうが b より安いか: 重み ÷ 生きる長さ が小さいほう（同じなら遠くまで生きるほう）
static bool ir_spill_cheaper(IrInst *a, IrInst *b, int64_t *wt) {
  int64_t la = a->end - a->start + 1, lb = b->end - b->start + 1;
  int64_t x = wt[a->id] * lb, y = wt[b->id] * la;
  if (x != y)
    return x < y;
  return a->end > b->end;
}

// 線形走査の状態
typedef struct {
  IrInst **list;      // 始まりの順
  int n;
  IrInst **active;    // 今生きている区間
  IrInst **inactive;  // 今は穴の区間
  int nactive, ninactive;
  int last_end[64];   // レジスタごとの、最後に割り当てた値の終わり
  bool *hot;          // ブロックの番号 → ループの中か（命令の並べ替えをしないか、ループがなければ NULL）
  int64_t *wt;        // 逃がす値を選ぶ重み
  // x1〜x7 を使うとき（low）: 引数（PARAM）は自分の入ってくるレジスタにだけ置ける。ほかの値は、引数を全部
  // 取り出した後（param_end）に始まるものだけ（まだ読んでいない引数のレジスタを壊さない）
  bool low, no67, lowf;
  uint8_t *preg;      // 呼び出しの引数などで決まるレジスタ（ir_fixed_hints）
  int param_end, fparam_end;
  bool *hinted;       // ほかの値のヒント（コピーで同じレジスタにまとめたい相手）になっている
} IrScan;

// 今の区間に使えるレジスタの組
typedef struct {
  const int *order;
  int norder;
  int free_until[64];  // 読むのは order のレジスタだけなので、その分だけ決める
} IrRegs;

// 逃がす値を選ぶ重み（2026-11-21）: 定義と使う所の数（ループ 1 つごとに 8 倍）。重みが生きる長さのわりに小さい値
// から逃がす（前は「いちばん遠くまで生きる値」で、QuickJS の JS_CallInternal では関数全体で使う pc などの、
// いちばんよく使う値が先に逃がされていた）
int64_t *ir_spill_weights(const int *depth) {
  int64_t *wt = ir_alloc(sizeof(int64_t) * (ir_nvals + 1));
  for (int i = 0; i < ir_norder; i++) {
    int64_t f = depth ? 1LL << 3 * MIN(depth[i], 4) : 1;
    for (IrInst *in = ir_order[i]->first; in; in = in->next) {
      IrInst *ops[3] = {in->a, in->b, in->c};
      if (in->id <= ir_nvals)
        wt[in->id] += f;
      for (int k = 0; k < 3; k++)
        if (ops[k] && ops[k]->id <= ir_nvals)
          wt[ops[k]->id] += f;
      for (int k = 0; k < in->nargs; k++)
        if (in->args[k] && in->args[k]->id <= ir_nvals)
          wt[in->args[k]->id] += f;
    }
  }
  return wt;
}

// 下位 32 ビットだけを使う拡張（mov になる）は、元と同じレジスタなら何も出さないので、元をヒントにする
// （2026-11-16。int の引数・値を別のレジスタに写す mov が多かった）
static void ir_scan_hints(IrScan *s) {
  for (int i = 0; i < s->n; i++) {
    IrInst *v = s->list[i];
    if (v->op == IR_EXT && v->low32 && v->size == 4 && !v->hint && !v->a->fp)
      v->hint = v->a;
  }
  s->hinted = ir_alloc(ir_nvals + 1);
  for (int i = 0; i < s->n; i++) {
    IrInst *h = ir_resolve(s->list[i]->hint);
    if (h && h->id <= ir_nvals)
      s->hinted[h->id] = true;
  }
}

static void ir_scan_init(IrScan *s, const int *web, const int *depth, int64_t *wt) {
  s->list = ir_alloc(sizeof(IrInst *) * (ir_nvals + 1));
  s->n = 0;
  for (int i = 0; i < ir_nvals; i++) {
    IrInst *v = ir_vals[i];
    if (v && v->nrng && (!web || web[i] == i) && (ir_needs_reg(v) || v->op == IR_PHI)) {
      v->rcur = 0;
      s->list[s->n++] = v;
    }
  }
  qsort(s->list, s->n, sizeof(IrInst *), ir_cmp_start);

  s->active = ir_alloc(sizeof(IrInst *) * (s->n + 1));
  s->inactive = ir_alloc(sizeof(IrInst *) * (s->n + 1));
  s->nactive = s->ninactive = 0;
  for (int r = 0; r < 64; r++)
    s->last_end[r] = -1;
  s->hot = NULL;
  if (opt_sched && depth) {
    s->hot = ir_alloc(ir_nblocks);
    for (int i = 0; i < ir_norder; i++)
      s->hot[ir_order[i]->id] = depth[i] > 0;
  }
  s->wt = wt;
  for (int i = 0; web && i < ir_nvals; i++) {   // まとめた値の重みは代表に。まとめたい相手も、代表を見る
    if (web[i] != i)
      s->wt[web[i]] += s->wt[i];
    IrInst *v = ir_vals[i], *h = v ? ir_resolve(v->hint) : NULL;
    if (h && h->id < ir_nvals)
      v->hint = web[h->id] == web[i] ? NULL : ir_vals[web[h->id]];
  }
  s->low = ir_low_ok(&s->no67);
  s->lowf = ir_low_fp_ok();
  s->preg = s->low || s->lowf ? ir_fixed_hints() : NULL;
  s->param_end = s->fparam_end = -1;
  for (int i = 0; i < s->n; i++)
    if (s->list[i]->op == IR_PARAM) {
      int *e = s->list[i]->fp ? &s->fparam_end : &s->param_end;
      *e = MAX(*e, s->list[i]->start);
    }
  ir_scan_hints(s);
}

// 位置 p まで進める: 終わった区間を外し、穴に入った・穴から出た区間を移す
static void ir_scan_advance(IrScan *s, int p) {
  for (int j = 0; j < s->nactive;) {
    IrInst *it = s->active[j];
    if (it->end <= p) {
      s->active[j] = s->active[--s->nactive];
    } else if (!ir_covers(it, p)) {
      s->inactive[s->ninactive++] = it;
      s->active[j] = s->active[--s->nactive];
    } else {
      j++;
    }
  }
  for (int j = 0; j < s->ninactive;) {
    IrInst *it = s->inactive[j];
    if (it->end <= p) {
      s->inactive[j] = s->inactive[--s->ninactive];
    } else if (ir_covers(it, p)) {
      s->active[s->nactive++] = it;
      s->inactive[j] = s->inactive[--s->ninactive];
    } else {
      j++;
    }
  }
}

// cur が使えるレジスタと、それぞれがいつまで空いているか
static void ir_scan_free(IrScan *s, IrInst *cur, IrRegs *g) {
  bool low = s->low && !cur->fp, lowf = s->lowf && cur->fp;
  g->order = lowf ? ir_falloc_order_low : cur->fp ? ir_falloc_order : low ? ir_alloc_order_low : ir_alloc_order;
  g->norder = lowf ? IR_NFREGS_LOW : cur->fp ? IR_NFREGS : low ? IR_NREGS_LOW : IR_NREGS;
  int *free_until = g->free_until;
  for (int k = 0; k < g->norder; k++) {
    int r = g->order[k];
    free_until[r] = !cur->cross_call || ir_callee_tab[r] ? INT32_MAX : 0;
  }
  if (low && s->no67)
    free_until[6] = free_until[7] = 0;
  if (low && cur->op == IR_CALL && cur->next && cur->next->op == IR_X1)
    free_until[1] = 0;    // x1 は、次の IR_X1 が読む
  if (low && (cur->op == IR_PARAM || cur->start <= s->param_end))
    for (int k = 0; k <= 7; k++)
      if (cur->op != IR_PARAM || k != cur->imm)
        free_until[ir_low_reg(k)] = 0;
  if (lowf && (cur->op == IR_PARAM || cur->start <= s->fparam_end))
    for (int k = 0; k <= 7; k++)
      if (cur->op != IR_PARAM || k != cur->imm)
        free_until[32 + k] = 0;
  if (ir_has_alloca && !cur->fp)
    free_until[28] = 0;   // フレームの土台（ir_fmem。alloca で sp が動くので）
  if (ir_has_ld4 && cur->fp)
    free_until[32 + 28] = 0;   // ld4・st4 の作業用（ir_vlist）
  for (int j = 0; j < s->nactive; j++)
    free_until[s->active[j]->reg] = 0;
  for (int j = 0; j < s->ninactive; j++) {
    int q = ir_next_intersection(s->inactive[j], cur);
    if (q >= 0 && q < free_until[s->inactive[j]->reg])
      free_until[s->inactive[j]->reg] = q;
  }
}

// 同じレジスタなら mov が要らなくなるもの。なければ 0
static int ir_pick_wanted(IrScan *s, IrInst *cur, const IrRegs *g) {
  if (cur->fp ? s->lowf : s->low) {
    // 引数は、空いていれば入ってくるレジスタのまま使う
    int own = cur->op == IR_PARAM && cur->imm >= 0 && cur->imm <= 7 ? (cur->fp ? 32 + (int)cur->imm : ir_low_reg((int)cur->imm)) : 0;
    if (own && g->free_until[own] >= cur->end)
      return own;
    // 呼び出しの引数・戻り値・return する値は、そのレジスタ（ir_fixed_hints。2026-11-27）
    // 合流の値（phi）は、まとめたい相手と同じレジスタにできるなら、そちらが先（ループの後の呼び出しの引数に合わせて、
    // 1 周ごとの mov を残していた。2026-12-23）
    int r = s->preg[cur->id];
    IrInst *h = cur->op == IR_PHI ? ir_resolve(cur->hint) : NULL;
    if (h && h->reg && ir_order_tab[h->reg] == (cur->fp ? 2 : 1) && g->free_until[h->reg] >= cur->end)
      return h->reg;
    if (r && g->free_until[r] >= cur->end)
      return r;
  }
  // まとめたい相手がまだ決まっていなければ、相手がまとめたい相手のレジスタ（x = x * f() のように、ループの頭と
  // 途中に 2 つ合流があるときなど。2026-12-23）。整数は、並べ替えの邪魔になって遅くなるものがあるので、しない
  IrInst *h = ir_resolve(cur->hint);
  if (cur->fp && h && !h->reg && !h->spill && h->hint)
    h = ir_resolve(h->hint);
  if (h && h->reg && ir_order_tab[h->reg] == (cur->fp ? 2 : 1) &&
      (h->reg >= 32 && h->reg < 40 ? s->lowf : !ir_is_low_reg(h->reg) || s->low) &&
      g->free_until[h->reg] >= cur->end)
    return h->reg;
  return 0;
}

// 空いているもののうち、最後に使い終わったのがいちばん前のもの（空いたばかりのレジスタをすぐ使うと、
// 関係のない命令どうしが同じレジスタの書き換えの順で縛られ、命令の並べ替え（sched_ops.c）が効かない）。
// 退避が要るレジスタ（x19〜x28・d8〜d15）をまだ使っていなければ、ループの中の値で、ほかに空いたばかり
// のものしかないときだけ新しく使う（入口と出口の退避が 1 組増える。2026-12-28 からループの外の値では使わない）
static int ir_pick_oldest(IrScan *s, IrInst *cur, const IrRegs *g) {
  int best = 0, fresh = 0;
  bool hot = s->hot && cur->bb && s->hot[cur->bb->id];
  for (int k = 0; k < g->norder; k++) {
    int r = g->order[k];
    if (g->free_until[r] < cur->end)
      continue;
    if (ir_callee_tab[r] && !ir_reg_used[r]) {
      if (!fresh)
        fresh = r;
      continue;
    }
    if (!best || s->last_end[r] < s->last_end[best])
      best = r;
  }
  if (best && (s->last_end[best] < 0 || cur->start - s->last_end[best] >= IR_REUSE_GAP || !fresh || !hot))
    return best;
  return fresh && hot ? fresh : 0;
}

// 空いているレジスタを選ぶ。なければ 0
static int ir_pick_reg(IrScan *s, IrInst *cur, const IrRegs *g) {
  int reg = ir_pick_wanted(s, cur, g);
  // コピーでまとめる値・広げる命令（元と同じレジスタなら何も出さない）は、いつも並びの順に
  if (!reg && opt_sched && !cur->hint && !s->hinted[cur->id] && cur->op != IR_EXT && cur->op != IR_COPY &&
      cur->op != IR_PHI)
    reg = ir_pick_oldest(s, cur, g);
  for (int k = 0; k < g->norder && !reg; k++)
    if (g->free_until[g->order[k]] >= cur->end)
      reg = g->order[k];
  return reg;
}

// 今生きている値 v のレジスタを cur に渡せるか（穴の区間とぶつからないか）
static bool ir_can_evict(IrScan *s, IrInst *v, IrInst *cur) {
  if (v->fp != cur->fp || (cur->cross_call && !ir_is_callee_reg(v->reg)))
    return false;
  if (v->reg == 1 && cur->op == IR_CALL && cur->next && cur->next->op == IR_X1)
    return false;
  for (int k = 0; k < s->ninactive; k++)
    if (s->inactive[k]->reg == v->reg && ir_next_intersection(s->inactive[k], cur) >= 0)
      return false;
  return true;
}

// 空いているレジスタがないとき: ほかの値を逃がしてそのレジスタを返すか、cur を逃がして 0 を返す。
// 整数の定数は逃がさず、使う所で作り直す（ir_srcA が mov する。2026-11-21。前は QuickJS の JS_CallInternal で
// 関数全体にまとめた定数がスタックに逃がされ、使うたびに読んでいた）。逃がす相手も定数を先に選ぶ
static int ir_scan_spill(IrScan *s, IrInst *cur) {
  if (cur->op == IR_CONST && !cur->fp)
    return 0;
  int victim = -1, cvict = -1;   // 逃がすのがいちばん安い値、いちばん遠くまで生きる定数
  for (int j = 0; j < s->nactive; j++) {
    IrInst *v = s->active[j];
    if (!ir_can_evict(s, v, cur))
      continue;
    if (victim < 0 || ir_spill_cheaper(v, s->active[victim], s->wt))
      victim = j;
    if (v->op == IR_CONST && !v->fp && (cvict < 0 || v->end > s->active[cvict]->end))
      cvict = j;
  }
  if (cvict < 0 && (victim < 0 || !ir_spill_cheaper(s->active[victim], cur, s->wt))) {
    if (!ir_page_addr(cur))     // ページの番地は、逃がさず使う所で作り直す（ir_srcA が adrp する）
      cur->spill = ir_new_spill(cur);
    return 0;
  }
  int j = cvict >= 0 ? cvict : victim;
  IrInst *v = s->active[j];
  int reg = v->reg;
  v->reg = 0;
  if (cvict < 0 && !ir_page_addr(v))
    v->spill = ir_new_spill(v);   // 定数なら、逃がす場所もなし（作り直す）
  s->active[j] = s->active[--s->nactive];
  return reg;
}

// 線形走査（Wimmer and Franz。区間を分けず、逃がすときは区間全体）
// web は、まとめた値の番号 → 代表の番号（ir_coalesce.c。なければ NULL）。depth は ir_loop_depths、wt は ir_spill_weights
void ir_linear_scan(const int *web, const int *depth, int64_t *wt) {
  IrScan s;
  ir_scan_init(&s, web, depth, wt);
  for (int i = 0; i < s.n; i++) {
    IrInst *cur = s.list[i];
    if (cur->cross_call && cur->fp && cur->fsz == VEC_FSZ)
      ir_unsupported();   // v8〜v15 も下位 64 ビットしか残らない（ベクトルのループは呼び出しを含まないので、来ない）
    ir_scan_advance(&s, cur->start);
    IrRegs g;
    ir_scan_free(&s, cur, &g);
    int reg = ir_pick_reg(&s, cur, &g);
    if (!reg)
      reg = ir_scan_spill(&s, cur);
    if (!reg)
      continue;
    cur->reg = reg;
    ir_reg_used[reg] = true;
    if (cur->end > s.last_end[reg])
      s.last_end[reg] = cur->end;
    s.active[s.nactive++] = cur;
  }
}

// 命令の並べ替え（sched_*.c。-fno-schedule-insns2 でしない）は、ループの中のブロックだけにかける。
// 1 回しか通らないところは並べ替えても速くならず、コンパイルの時間だけかかる（全部にかけると、
// 実機でコンパイルが 1 割遅くなった）。ループは並び（逆後順）で前に戻る辺で見分ける（目安なので、
// 既約でない形を見誤っても、並べ替えるかどうかが変わるだけ）
// 並びの i 番目のブロックが、いくつのループの中にあるか（ループがなければ NULL）
int *ir_loop_depths(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks);
  for (int i = 0; i < ir_norder; i++)
    pos[ir_order[i]->id] = i + 1;
  int *diff = ir_alloc(sizeof(int) * (ir_norder + 1));
  bool any = false;
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i];
    for (int k = 0; k < bb->nsucc; k++) {
      IrBlock *s = bb->succ[k];
      while (!pos[s->id])     // 並びから外した、先へ飛ぶだけのブロック（ir_drop_empty_blocks）
        s = s->succ[0];
      int j = pos[s->id] - 1;
      if (j <= i) {
        diff[j]++;
        diff[i + 1]--;
        any = true;
      }
    }
  }
  if (!any)
    return NULL;
  for (int i = 1; i < ir_norder; i++)
    diff[i] += diff[i - 1];
  return diff;
}

bool *ir_hot_blocks(void) {
  int *depth = ir_loop_depths();
  bool *hot = depth ? ir_alloc(ir_norder) : NULL;
  for (int i = 0; hot && i < ir_norder; i++)
    hot[i] = depth[i] > 0;
  return hot;
}
