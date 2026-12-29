// 中間表現: ブロックの並び（ir_order）を決める。ループの頭を終わりに置く、ループの外のブロックを後ろへ移す

#include "ir_int.h"

// ブロックの番号 → 並びの位置（pos）と、ループの頭の番号 → 戻ってくるブロックのうち、いちばん後ろの位置（latch）。
// ループがなければ false
static bool ir_find_latches(int *pos, int *latch) {
  for (int i = 0; i < ir_norder; i++)
    pos[ir_order[i]->id] = i;
  bool any = false;
  for (int i = 0; i < ir_norder; i++)
    for (int k = 0; k < ir_order[i]->nsucc; k++) {
      int id = ir_order[i]->succ[k]->id;
      if (pos[id] > 0 && pos[id] < i)
        latch[id] = i, any = true;
    }
  return any;
}

// 条件が頭にあるループ（while (*p) など。メモリを読む条件は反転しない）の頭を、ループの終わりに置く（2026-12-23）:
//   頭: 条件で外へ; 本体…; b 頭   →   b 頭; 本体…; 頭: 条件で本体へ
// 命令は増やさず、1 周ごとの b が 1 つ減る。入るときに b が 1 つ増えるが、外へ出る分岐が落ちるだけになるので、
// 1 周もしなくても、飛ぶ数は変わらない
#define ROTATE_MAX 400

static void ir_rotate_loops(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks);
  int *latch = ir_alloc(sizeof(int) * ir_nblocks);
  if (!ir_find_latches(pos, latch))
    return;
  for (int h = ir_norder - 1; h > 0; h--) {     // 内側（後ろ）から。動かすのは h より後ろだけ
    IrBlock *H = ir_order[h];
    int t = latch[H->id];
    if (!t || t - h > ROTATE_MAX || H->last->op != IR_CBR || ir_order[t]->last->op != IR_BR)
      continue;
    int a = pos[H->succ[0]->id], b = pos[H->succ[1]->id];
    if (!((a == h + 1 && b > t) || (b == h + 1 && a > t)))
      continue;
    memmove(&ir_order[h], &ir_order[h + 1], sizeof(IrBlock *) * (t - h));
    ir_order[t] = H;
    for (int i = h; i <= t; i++)
      pos[ir_order[i]->id] = i;
  }
}

// ループの途中に挟まった、ループの外のブロック（if (見つかった) { …; break; } の中など）を、ループの後ろへ移す（2026-12-23）。
// 挟まっていると、1 周ごとに飛び越す分岐が 1 つ増える（連結リストを探すループなど）
static void ir_move_exits(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks), *latch = ir_alloc(sizeof(int) * ir_nblocks);
  int *mark = ir_alloc(sizeof(int) * ir_nblocks);     // ループの中のブロックに、頭の番号 + 1
  if (!ir_find_latches(pos, latch))
    return;
  IrBlock **work = ir_alloc(sizeof(IrBlock *) * (ROTATE_MAX + 2)), **out = ir_alloc(sizeof(IrBlock *) * (ROTATE_MAX + 2));
  for (int h = ir_norder - 1; h > 0; h--) {     // 内側（後ろ）から
    IrBlock *H = ir_order[h];
    int t = latch[H->id], n = 0;
    if (!t || t - h > ROTATE_MAX)
      continue;
    t = 0;
    for (int p = 0; p < H->npreds; p++)         // 中のループの並べ替えで動いているので、位置を取り直す
      if (pos[H->preds[p]->id] > t)
        t = pos[H->preds[p]->id];
    if (t <= h || t - h > ROTATE_MAX)
      continue;
    // 戻ってくるブロックから前任をさかのぼって、頭まで
    mark[H->id] = H->id + 1;
    bool ok = true;
    for (int p = 0; p < H->npreds; p++)
      if (pos[H->preds[p]->id] > h && mark[H->preds[p]->id] != H->id + 1) {
        mark[H->preds[p]->id] = H->id + 1;
        work[n++] = H->preds[p];
      }
    for (int i = 0; i < n && ok; i++)
      for (int p = 0; p < work[i]->npreds; p++) {
        IrBlock *q = work[i]->preds[p];
        if (mark[q->id] == H->id + 1)
          continue;
        if (pos[q->id] < h || pos[q->id] > t) {
          ok = false;       // 途中から入れるループ・並びからはみ出したもの
          break;
        }
        mark[q->id] = H->id + 1;
        work[n++] = q;
      }
    if (!ok || n + 1 == t - h + 1)
      continue;
    int k = h, no = 0;
    for (int i = h; i <= t; i++)
      if (mark[ir_order[i]->id] == H->id + 1)
        ir_order[k++] = ir_order[i];
      else
        out[no++] = ir_order[i];
    memcpy(ir_order + k, out, sizeof(IrBlock *) * no);
    for (int i = h; i <= t; i++)
      pos[ir_order[i]->id] = i;
  }
}

TLS int ir_nmain;

// 戻らない呼び出し（assert の失敗・abort・error など）で終わるブロックと、そこへしか行かないブロックを、関数の出口より後ろへ
// 移す（GCC と同じ。2026-12-29）。前は途中に挟まり、ふだん通る道が毎回飛び越していた
static void ir_move_cold(void) {
  ir_nmain = ir_norder;
  bool *cold = ir_alloc(ir_nblocks);
  int n = 0;
  for (int i = ir_norder - 1; i > 0; i--) {     // 後ろから（行き先は、ふつう後ろにある）
    IrBlock *bb = ir_order[i];
    IrInst *t = bb->last;
    if (!t)
      continue;
    bool c = t->op == IR_UNREACH && t->prev && t->prev->op == IR_CALL;
    if (t->op == IR_BR || t->op == IR_CBR) {
      c = true;
      for (int k = 0; k < bb->nsucc; k++)
        c &= cold[bb->succ[k]->id];
    }
    cold[bb->id] = c;
    n += c;
  }
  if (!n)
    return;
  IrBlock **out = ir_alloc(sizeof(IrBlock *) * n);
  int k = 0, no = 0;
  for (int i = 0; i < ir_norder; i++)
    if (cold[ir_order[i]->id])
      out[no++] = ir_order[i];
    else
      ir_order[k++] = ir_order[i];
  memcpy(ir_order + k, out, sizeof(IrBlock *) * no);
  ir_nmain = k;
}

// ir_order（ブロックの並び）と ir_vals（番号 → 値）を作る
void ir_make_order(void) {
  // ブロックの並び（深さ優先の帰りがけ順の逆）
  ir_order = ir_alloc(sizeof(IrBlock *) * ir_nblocks);
  ir_norder = 0;
  bool *seen = ir_alloc(ir_nblocks);
  ir_dfs_order(ir_blocks[0], seen);
  for (int i = 0; i < ir_norder / 2; i++) {
    IrBlock *t = ir_order[i];
    ir_order[i] = ir_order[ir_norder - 1 - i];
    ir_order[ir_norder - 1 - i] = t;
  }
  ir_move_exits();
  ir_rotate_loops();
  ir_move_cold();

  ir_vals = ir_alloc(sizeof(IrInst *) * (ir_nvals + ir_nblocks + 1));    // ir_fold_subs がブロックに 1 つまで足す
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      ir_vals[in->id] = in;
}
