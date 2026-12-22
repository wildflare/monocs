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

// 割り当てるレジスタの組（1: 整数 ir_alloc_order、2: 浮動小数点 ir_falloc_order）
static const uint8_t ir_order_tab[64] = {
  [1] = 1, [2] = 1, [3] = 1, [4] = 1, [5] = 1, [6] = 1, [7] = 1,
  [9] = 1, [10] = 1, [11] = 1, [12] = 1, [13] = 1, [14] = 1, [15] = 1,
  [19] = 1, [20] = 1, [21] = 1, [22] = 1, [23] = 1, [24] = 1, [25] = 1, [26] = 1, [27] = 1, [28] = 1,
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

// 線形走査（Wimmer and Franz。区間を分けず、逃がすときは区間全体）
void ir_linear_scan(void) {
  IrInst **list = ir_alloc(sizeof(IrInst *) * (ir_nvals + 1));
  int n = 0;
  for (int i = 0; i < ir_nvals; i++) {
    IrInst *v = ir_vals[i];
    if (v && v->nrng && (ir_needs_reg(v) || v->op == IR_PHI)) {
      v->rcur = 0;
      list[n++] = v;
    }
  }
  qsort(list, n, sizeof(IrInst *), ir_cmp_start);

  IrInst **active = ir_alloc(sizeof(IrInst *) * (n + 1));
  IrInst **inactive = ir_alloc(sizeof(IrInst *) * (n + 1));
  int nactive = 0, ninactive = 0;
  int last_end[64];   // レジスタごとの、最後に割り当てた値の終わり
  for (int r = 0; r < 64; r++)
    last_end[r] = -1;
  bool has_loop = opt_sched && ir_hot_blocks();
  // 逃がす値を選ぶ重み（2026-11-21）: 定義と使う所の数（ループの中は 8 倍）。重みが生きる長さのわりに小さい値
  // から逃がす（前は「いちばん遠くまで生きる値」で、QuickJS の JS_CallInternal では関数全体で使う pc などの、
  // いちばんよく使う値が先に逃がされていた）
  int64_t *wt = ir_alloc(sizeof(int64_t) * (ir_nvals + 1));
  {
    bool *hotb = ir_hot_blocks();
    for (int i = 0; i < ir_norder; i++) {
      int64_t f = hotb && hotb[i] ? 8 : 1;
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
  }
  // x1〜x7 を使うとき: 引数（PARAM）は自分の入ってくるレジスタにだけ置ける。ほかの値は、引数を全部
  // 取り出した後に始まるものだけ（まだ読んでいない引数のレジスタを壊さない）
  bool no67;
  bool low = ir_low_ok(&no67);
  uint8_t *preg = low ? ir_fixed_hints() : NULL;
  int param_end = -1;
  if (low)
    for (int i = 0; i < n; i++)
      if (list[i]->op == IR_PARAM && list[i]->start > param_end)
        param_end = list[i]->start;
  // 下位 32 ビットだけを使う拡張（mov になる）は、元と同じレジスタなら何も出さないので、元をヒントにする
  // （2026-11-16。int の引数・値を別のレジスタに写す mov が多かった）
  for (int i = 0; i < n; i++)
    if (list[i]->op == IR_EXT && list[i]->low32 && list[i]->size == 4 && !list[i]->hint && !list[i]->a->fp)
      list[i]->hint = list[i]->a;
  bool *hinted = ir_alloc(ir_nvals + 1);  // ほかの値のヒント（コピーで同じレジスタにまとめたい相手）になっている
  for (int i = 0; i < n; i++) {
    IrInst *h = ir_resolve(list[i]->hint);
    if (h && h->id <= ir_nvals)
      hinted[h->id] = true;
  }
  for (int i = 0; i < n; i++) {
    IrInst *cur = list[i];
    int p = cur->start;
    for (int j = 0; j < nactive;) {
      IrInst *it = active[j];
      if (it->end <= p) {
        active[j] = active[--nactive];
      } else if (!ir_covers(it, p)) {
        inactive[ninactive++] = it;
        active[j] = active[--nactive];
      } else {
        j++;
      }
    }
    for (int j = 0; j < ninactive;) {
      IrInst *it = inactive[j];
      if (it->end <= p) {
        inactive[j] = inactive[--ninactive];
      } else if (ir_covers(it, p)) {
        active[nactive++] = it;
        inactive[j] = inactive[--ninactive];
      } else {
        j++;
      }
    }

    // 読むのは order のレジスタだけなので、その分だけ決める（2026-11-16。前は 64 個を 0 にしていた）
    int free_until[64];
    const int *order = cur->fp ? ir_falloc_order : low ? ir_alloc_order_low : ir_alloc_order;
    int norder = cur->fp ? IR_NFREGS : low ? IR_NREGS_LOW : IR_NREGS;
    for (int k = 0; k < norder; k++) {
      int r = order[k];
      free_until[r] = !cur->cross_call || ir_callee_tab[r] ? INT32_MAX : 0;
    }
    if (low && !cur->fp && no67)
      free_until[6] = free_until[7] = 0;
    if (low && !cur->fp) {
      if (cur->op == IR_PARAM) {
        for (int k = 0; k <= 7; k++)
          if (k != cur->imm)
            free_until[ir_low_reg(k)] = 0;
      } else if (cur->start <= param_end) {
        for (int k = 0; k <= 7; k++)
          free_until[ir_low_reg(k)] = 0;
      }
    }
    if (ir_has_alloca && !cur->fp)
      free_until[28] = 0;   // フレームの土台（ir_fmem。alloca で sp が動くので）
    for (int j = 0; j < nactive; j++)
      free_until[active[j]->reg] = 0;
    for (int j = 0; j < ninactive; j++) {
      int q = ir_next_intersection(inactive[j], cur);
      if (q >= 0 && q < free_until[inactive[j]->reg])
        free_until[inactive[j]->reg] = q;
    }

    int reg = 0;
    // 引数は、空いていれば入ってくるレジスタのまま使う（写す mov が要らない）
    if (low && cur->op == IR_PARAM && !cur->fp && cur->imm >= 0 && cur->imm <= 7 &&
        free_until[ir_low_reg((int)cur->imm)] >= cur->end)
      reg = ir_low_reg((int)cur->imm);
    // 呼び出しの引数・戻り値・return する値は、そのレジスタ（ir_fixed_hints。2026-11-27）
    if (!reg && low && !cur->fp && preg[cur->id] && free_until[preg[cur->id]] >= cur->end)
      reg = preg[cur->id];
    IrInst *h = reg ? NULL : ir_resolve(cur->hint);
    if (h && h->reg && ir_order_tab[h->reg] == (cur->fp ? 2 : 1) && (!ir_is_low_reg(h->reg) || low) &&
        free_until[h->reg] >= cur->end)
      reg = h->reg;
    // 空いているもののうち、最後に使い終わったのがいちばん前のもの（空いたばかりのレジスタをすぐ使うと、
    // 関係のない命令どうしが同じレジスタの書き換えの順で縛られ、命令の並べ替え（sched.inc）が効かない）。
    // 退避が要るレジスタ（x19〜x28・d8〜d15）をまだ使っていなければ、ループのある関数で、ほかに空いたばかり
    // のものしかないときだけ新しく使う（入口と出口の退避が 1 組増える）
    // コピーでまとめる値・広げる命令（元と同じレジスタなら何も出さない）は今までどおり
    if (!reg && opt_sched && !cur->hint && !hinted[cur->id] && cur->op != IR_EXT && cur->op != IR_COPY &&
        cur->op != IR_PHI) {
      int best = 0, fresh = 0;
      for (int k = 0; k < norder; k++) {
        int r = order[k];
        if (free_until[r] < cur->end)
          continue;
        if (ir_callee_tab[r] && !ir_reg_used[r]) {
          if (!fresh)
            fresh = r;
          continue;
        }
        if (!best || last_end[r] < last_end[best])
          best = r;
      }
      if (best && (last_end[best] < 0 || cur->start - last_end[best] >= IR_REUSE_GAP || !fresh || !has_loop))
        reg = best;
      else if (fresh && has_loop)
        reg = fresh;
    }
    for (int k = 0; k < norder && !reg; k++)
      if (free_until[order[k]] >= cur->end)
        reg = order[k];

    if (!reg) {
      // 空いているレジスタがない: 一番遅くまで使われる値（それが cur なら cur）を逃がす
      int victim = -1;
      for (int j = 0; j < nactive; j++) {
        int r = active[j]->reg;
        if (active[j]->fp != cur->fp || (cur->cross_call && !ir_is_callee_reg(r)))
          continue;
        bool blocked = false;
        for (int k = 0; k < ninactive && !blocked; k++)
          if (inactive[k]->reg == r && ir_next_intersection(inactive[k], cur) >= 0)
            blocked = true;
        if (blocked)
          continue;
        if (victim < 0 || ir_spill_cheaper(active[j], active[victim], wt))
          victim = j;
      }
      // 整数の定数は逃がさず、使う所で作り直す（ir_srcA が mov する。2026-11-21。前は QuickJS の JS_CallInternal で
      // 関数全体にまとめた定数がスタックに逃がされ、使うたびに読んでいた）。逃がす相手も定数を先に選ぶ
      if (cur->op == IR_CONST && !cur->fp)
        continue;
      int cvict = -1;
      for (int j = 0; j < nactive; j++)
        if (active[j]->op == IR_CONST && !active[j]->fp && active[j]->fp == cur->fp &&
            !(cur->cross_call && !ir_is_callee_reg(active[j]->reg))) {
          bool blocked = false;
          for (int k = 0; k < ninactive && !blocked; k++)
            if (inactive[k]->reg == active[j]->reg && ir_next_intersection(inactive[k], cur) >= 0)
              blocked = true;
          if (!blocked && (cvict < 0 || active[j]->end > active[cvict]->end))
            cvict = j;
        }
      if (cvict >= 0) {
        IrInst *v = active[cvict];
        reg = v->reg;
        v->reg = 0;             // 逃がす場所もなし（作り直す）
        active[cvict] = active[--nactive];
      } else if (victim >= 0 && ir_spill_cheaper(active[victim], cur, wt)) {
        IrInst *v = active[victim];
        reg = v->reg;
        v->reg = 0;
        v->spill = ir_new_spill();
        active[victim] = active[--nactive];
      } else {
        cur->spill = ir_new_spill();
        continue;
      }
    }
    cur->reg = reg;
    ir_reg_used[reg] = true;
    if (cur->end > last_end[reg])
      last_end[reg] = cur->end;
    active[nactive++] = cur;
  }
}

// 命令の並べ替え（sched.inc。-fno-schedule-insns2 でしない）は、ループの中のブロックだけにかける。
// 1 回しか通らないところは並べ替えても速くならず、コンパイルの時間だけかかる（全部にかけると、
// 実機でコンパイルが 1 割遅くなった）。ループは並び（逆後順）で前に戻る辺で見分ける（目安なので、
// 既約でない形を見誤っても、並べ替えるかどうかが変わるだけ）
bool *ir_hot_blocks(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks);
  for (int i = 0; i < ir_norder; i++)
    pos[ir_order[i]->id] = i;
  int *diff = ir_alloc(sizeof(int) * (ir_norder + 1));
  bool any = false;
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i];
    for (int k = 0; k < bb->nsucc; k++) {
      int j = pos[bb->succ[k]->id];
      if (j <= i) {
        diff[j]++;
        diff[i + 1]--;
        any = true;
      }
    }
  }
  if (!any)
    return NULL;
  bool *hot = ir_alloc(ir_norder);
  int run = 0;
  for (int i = 0; i < ir_norder; i++) {
    run += diff[i];
    hot[i] = run > 0;
  }
  return hot;
}
