// OpenMP の target: 本体の前と後ろ（ユニフォームを読む、VPM と DMA の設定、次の塊へ進む、終わりの書き出し）

#include "qpu_int.h"

// collapse(2): X >= W の要素は X -= W、Y += 1（W が小さければ何回も）
static void qg_normalize(QGen *g, int id, int one) {
  char beg[24], end[24];
  snprintf(beg, sizeof beg, "norm%d", id);
  snprintf(end, sizeof end, "norm%d_end", id);
  int x = g->lane_reg[1], y = g->lane_reg[0];
  qg_label(g, beg);
  qg_op2(g, "sub", "", true, -1, x, g->w_reg);
  qg_branch(g, ".alln", end);
  qg_op2(g, "sub", ".ifnn", false, x, x, g->w_reg);
  qg_op2(g, "add", ".ifnn", false, y, y, one);
  qg_branch(g, "", beg);
  qg_label(g, end);
}

// 「op dst, args」（args は決まったレジスタだけなので、読むレジスタは知らせない）
static void qg_set(QGen *g, const char *op, int dst, const char *args) {
  char line[96];
  snprintf(line, sizeof line, "%s %s, %s", op, qg_name(dst), args);
  qg_line(g, line, dst, NULL, 0);
}

static void qg_ldi(QGen *g, int dst, uint32_t val) {
  char num[16];
  snprintf(num, sizeof num, "0x%x", val);
  qg_set(g, "ldi", dst, num);
}

// 読むだけの配列の、番地 + off の値を TMU1 に頼む
static void qg_request(QGen *g, int off) {
  for (int j = 0; j < g->narr; j++) {
    if (!g->arr_ro[j])
      continue;
    char line[64];
    int src[2] = {g->arr_reg[j], off};
    snprintf(line, sizeof line, "add r1, %s, %s", qg_name(src[0]), qg_name(src[1]));
    qg_line(g, line, QG_ACC + 1, src, 2);
    qg_raw(g, "mov tmu1_s, r1");
  }
}

// 塊の始め: 読むだけの配列の値を受け取り（前の塊か前置きで頼んだもの）、次の塊の分を頼む
void qg_receive(QGen *g) {
  for (int j = 0; j < g->narr; j++)
    if (g->arr_ro[j]) {
      qg_raw(g, "nop ; ldtmu1");
      qg_set(g, "mov", g->arr_pin[j], "r4");
      g->arr_val[j] = g->arr_pin[j];
      g->nmem++;
    }
  qg_request(g, g->nextoff_reg);
}

// 前置きの 1: ユニフォームを読む。並びは 塊の数、歩幅（バイト）、最初の I（collapse(2) なら最初の X）、
// I（X）の歩幅、W（1 次元は 0）、最初の Y（1 次元は 0）、配列の番地…、外の変数…、reduction の書き出し先…
static void qg_read_uniforms(QGen *g, int cnt) {
  bool two = g->dims == 2;
  qg_unif(g, cnt);
  qg_unif(g, g->stride_reg);
  qg_raw(g, "mov r0, unif");
  qg_raw(g, "mov r1, elem_num");
  qg_set(g, "add", g->lane_reg[two], "r0, r1");
  qg_unif(g, g->astep_reg);
  qg_unif(g, g->w_reg);
  qg_unif(g, two ? g->lane_reg[0] : -1);
  for (int j = 0; j < g->narr; j++)
    qg_unif(g, g->arr_reg[j]);
  for (int k = 0; k < g->nsc; k++)
    qg_unif(g, g->sc_reg[k]);
  for (int r = 0; r < g->nred; r++)
    qg_unif(g, g->red_addr[r]);
  for (int k = 0; k < g->ngat; k++)
    qg_unif(g, g->gat_reg[k]);
  for (int k = 0; k < g->nsct; k++)
    qg_unif(g, g->sct_reg[k]);
  if (g->nsct)
    qg_unif(g, g->dummy_reg);
}

// 前置きの 2: VPM と DMA の設定の値を作る（docs/qpu.md、samples/qpu_vec.c と同じ。読み込みは qpu_num 行目）
static void qg_setup_vpm(QGen *g) {
  qg_raw(g, "mov r1, qpu_num");
  qg_raw(g, "ldi r2, 0x81011000");
  qg_raw(g, "shl r3, r1, 4");
  qg_set(g, "or", g->setup_dmald, "r2, r3");
  qg_raw(g, "ldi r2, 0x101a00");
  qg_set(g, "or", g->setup_vpmrd, "r2, r1");
  // 書き出しは VPM の 12 + qpu_num * 4 行目から 4 行（読み込みの行と分け、書き出しの DMA の間も読み込める）。
  // ためない書き出しは最後の行、ためる配列は batch 行ずつ
  qg_raw(g, "shl r1, r1, 2");
  qg_raw(g, "add r1, r1, 12");
  qg_raw(g, "add r3, r1, 3");
  qg_raw(g, "ldi r2, 0x1a00");
  qg_set(g, "or", g->setup_vpmwr, "r2, r3");
  qg_raw(g, "ldi r2, 0x80904000");
  qg_raw(g, "shl r3, r3, 7");
  qg_set(g, "or", g->setup_dmast, "r2, r3");
  if (g->nsct) {
    // 1 語の DMA（UNITS 1、DEPTH 1、横）: ためない書き出しの行の要素 X（X は要素ごとに足す）
    qg_raw(g, "ldi r2, 0x80814000");
    qg_set(g, "or", g->sct_setup_reg, "r2, r3");
  }
}

// 前置きの 3: ためて書き出す配列の設定（r1 は書き出しの最初の行。qg_setup_vpm の続き）
static void qg_setup_batch(QGen *g) {
  char line[64];
  for (int j = 0, off = 0; j < g->narr; j++) {
    if (!g->arr_batch[j])
      continue;
    snprintf(line, sizeof line, "add r3, r1, %d", off);
    qg_raw(g, line);
    off += g->batch;
    qg_raw(g, "ldi r2, 0x1a00");
    qg_set(g, "or", g->bvpm_reg[j], "r2, r3");
    qg_raw(g, "ldi r2, 0x80104000");      // 行の数（UNITS）は書き出すときに足す
    qg_raw(g, "shl r3, r3, 7");
    qg_set(g, "or", g->bdma_reg[j], "r2, r3");
  }
  if (!g->batch)
    return;
  // DMA の行と行の間（メモリの上）: この QPU の次の塊までの距離 - 64 バイト
  qg_raw(g, "ldi r2, 64");
  snprintf(line, sizeof line, "sub r3, %s, r2", qg_name(g->stride_reg));
  qg_line(g, line, QG_ACC + 3, &g->stride_reg, 1);
  qg_raw(g, "ldi r2, 0xc0000000");
  qg_raw(g, "or r3, r3, r2");
  qg_raw(g, "mov vw_setup, r3");
  qg_set(g, "mov", g->sub_reg, "0");
}

// ループの前に置く部分
void qg_prologue(QGen *g, int cnt, int one) {
  qg_read_uniforms(g, cnt);
  for (int k = 0; k < g->ncst; k++)
    qg_ldi(g, g->cst_reg[k], g->cst[k]);
  for (int r = 0; r < g->nred; r++)
    qg_ldi(g, g->red_home[r], qg_red_identity(g->red_op[r], g->red_float[r]));
  qg_setup_vpm(g);
  qg_setup_batch(g);

  // 読むだけの配列: 最初の塊の分を頼む（TMU1。ばらばらの番地の読み出しは TMU0）
  char line[64];
  qg_raw(g, "mov r1, elem_num");
  qg_raw(g, "shl r1, r1, 2");
  qg_set(g, "mov", g->laneoff_reg, "r1");
  snprintf(line, sizeof line, "add %s, r1, %s", qg_name(g->nextoff_reg), qg_name(g->stride_reg));
  qg_line(g, line, g->nextoff_reg, &g->stride_reg, 1);
  qg_raw(g, "nop");
  qg_request(g, g->laneoff_reg);
  if (g->dims == 2)
    qg_normalize(g, 0, one);
  qg_raw(g, "nop");
  qg_label(g, "loop");
}

// 「mov to, レジスタ」（to は特別なレジスタ）
static void qg_send(QGen *g, const char *to, int reg) {
  char line[64];
  snprintf(line, sizeof line, "mov %s, %s", to, qg_name(reg));
  qg_line(g, line, -1, &reg, 1);
}

// 本体の後ろ: 次の塊へ進んで戻る。終わったら、ためた残りと reduction の途中の値を書き出す
void qg_epilogue(QGen *g, int cnt, int one) {
  char line[64];
  int ln = g->lane_reg[g->dims == 2];
  // 次の塊へ（配列の番地は A、歩幅は B）
  for (int j = 0; j < g->narr; j++)
    qg_op(g, "add", g->arr_reg[j], g->arr_reg[j], g->stride_reg);
  if (g->batch) {
    // batch 個たまったら書き出す
    qg_op(g, "add", g->sub_reg, g->sub_reg, QG_IMM + 1);
    qg_op2(g, "sub", "", true, -1, g->sub_reg, QG_IMM + g->batch);
    qg_branch(g, ".allnz", "batch_kept");
    qg_flush(g);
    qg_op(g, "mov", g->sub_reg, QG_IMM + 0, -1);
    qg_label(g, "batch_kept");
  }
  qg_op(g, "add", ln, ln, g->astep_reg);
  if (g->dims == 2)
    qg_normalize(g, 1, one);
  snprintf(line, sizeof line, "sub.setf %s, %s, 1", qg_name(cnt), qg_name(cnt));
  qg_line(g, line, cnt, &cnt, 1);
  qg_branch(g, ".anynz", "loop");

  if (g->batch) {
    qg_op2(g, "mov", "", true, -1, g->sub_reg, -1);
    qg_branch(g, ".allz", "batch_done");
    qg_flush(g);
    qg_label(g, "batch_done");
  }
  // 最後の塊の後に頼んだ分（使わない）を受け取って捨てる
  for (int j = 0; j < g->narr; j++)
    if (g->arr_ro[j])
      qg_raw(g, "nop ; ldtmu1");
  qg_raw(g, "mov -, vw_wait");
  // reduction: 16 の要素の途中の値を書き出す（ランタイムがまとめる）
  for (int r = 0; r < g->nred; r++) {
    qg_send(g, "vw_setup", g->setup_vpmwr);
    qg_send(g, "vpm", g->red_home[r]);
    qg_send(g, "vw_setup", g->setup_dmast);
    qg_send(g, "vw_addr", g->red_addr[r]);
    qg_raw(g, "mov -, vw_wait");
  }
  qg_raw(g, "nop ; thrend");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
}
