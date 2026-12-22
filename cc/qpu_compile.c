// OpenMP の target を GPU に: ループ全体

#include "qpu_int.h"

// 本体の字句に、GPU に出せない書き方があれば理由（木に読む前に。読むと関数の状態が変わるもの）
static const char *qg_prescan(Token *tok, Token *end) {
  for (; tok != end && tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_STR)
      return "a string (not on the GPU)";
    static const char *const kw[] = {"switch", "case",    "default", "goto",          "return",       "static",
                                     "asm",    "__asm__", "__asm",   "_Thread_local", "thread_local", "__label__"};
    for (size_t i = 0; i < sizeof kw / sizeof *kw; i++)
      if (equal(tok, kw[i]))
        return equal(tok, "switch") || equal(tok, "case") || equal(tok, "default") ? "switch (not yet on the GPU)"
                                                                                    : "this statement (not on the GPU)";
    if (tok->kind == TK_LPAREN && tok->next->kind == TK_LCURLY)
      return "a statement expression (not on the GPU)";
  }
  return NULL;
}

static void qg_declare_lane(Token *vtok, Obj **out) {
  Obj *v = new_lvar(ty_int);
  push_var_name2(vtok->loc, vtok->len, vtok, v);
  *out = v;
}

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

// 決まったレジスタ（A: 数・I・X・Y、B: 歩幅など）。数のレジスタを返す
static int qg_fixed_regs(QGen *g, bool two) {
  int cnt = qg_alloc(g, 0);
  g->lane_reg[0] = qg_alloc(g, 0);
  if (two)
    g->lane_reg[1] = qg_alloc(g, 0);
  g->astep_reg = qg_alloc(g, 1);
  g->w_reg = qg_alloc(g, 1);
  g->stride_reg = qg_alloc(g, 1);
  g->setup_dmald = qg_alloc(g, 1);
  g->setup_vpmrd = qg_alloc(g, 1);
  g->setup_vpmwr = qg_alloc(g, 1);
  g->setup_dmast = qg_alloc(g, 1);
  g->laneoff_reg = qg_alloc(g, 1);
  g->nextoff_reg = qg_alloc(g, 1);
  return cnt;
}

// 書くだけの配列を、VPM に何塊ずつためるかを決めて、そのためのレジスタを取る
static void qg_choose_batch(QGen *g) {
  // VPM の行: 読み込みは qpu_num 行目、書き出しは 12 + qpu_num * 4 から 4 行（ためる配列に batch 行ずつ、
  // ためない書き出しは最後の行）
  int nb = 0, nnb = 0;
  for (int j = 0; j < g->narr; j++) {
    g->arr_batch[j] = !g->arr_ro[j] && !g->arr_loaded[j];
    nb += g->arr_batch[j];
    nnb += !g->arr_ro[j] && !g->arr_batch[j];
  }
  g->batch = nb && !getenv("SLIMCC_QPU_NO_BATCH") ? (4 - (nnb > 0 || g->nsct > 0)) / nb : 0;
  if (g->batch < 2)
    g->batch = 0;
  g->sub_reg = -1;
  for (int j = 0; j < g->narr; j++) {
    if (!g->batch)
      g->arr_batch[j] = false;
    g->bvpm_reg[j] = g->bdma_reg[j] = -1;
    if (g->arr_batch[j]) {
      g->bvpm_reg[j] = qg_alloc(g, 1);
      g->bdma_reg[j] = qg_alloc(g, 1);
    }
  }
  if (g->batch)
    g->sub_reg = qg_alloc(g, 0);
}

// 2 回目の前に: 1 回目で見つけた、ループ全体で使う値（配列の番地・外の変数・定数・reduction）のレジスタを先に取る。
// 1 回目は見つけた順に取ったので、その前の一時の値と同じレジスタになりうる（ループで戻ると壊れる）
static int qg_second_pass(QGen *g, bool two) {
  free(g->text.p);
  g->text = (OmpStr){0};
  memset(g->owner, 0, sizeof g->owner);
  g->ntemps = 0;
  g->toggle = false;
  g->last_w = -1;
  g->flags_mask = -1;
  g->nlabel = 0;
  g->nloc = 0;
  g->nloops = 0;
  g->has_loop = false;
  g->nops = g->nmem = 0;
  int cnt = qg_fixed_regs(g, two);
  g->pass2 = true;
  g->stored = false;
  for (int j = 0; j < g->narr; j++) {
    g->arr_reg[j] = qg_alloc(g, 0);
    g->arr_val[j] = -1;
    g->arr_ro[j] = !g->arr_written[j];
    g->arr_written[j] = false;
    g->arr_pin[j] = g->arr_ro[j] ? qg_alloc(g, -1) : -1;
  }
  qg_choose_batch(g);
  for (int k = 0; k < g->nsc; k++)
    g->sc_reg[k] = qg_alloc(g, 1);
  for (int k = 0; k < g->ncst; k++)
    g->cst_reg[k] = qg_alloc(g, 1);
  for (int k = 0; k < g->ngat; k++)
    g->gat_reg[k] = qg_alloc(g, 1);
  for (int k = 0; k < g->nsct; k++)
    g->sct_reg[k] = qg_alloc(g, 1);
  g->dummy_reg = -1;
  if (g->nsct) {
    g->dummy_reg = qg_alloc(g, 1);
    g->sct_setup_reg = qg_alloc(g, 1);
    g->sct_su_reg = qg_alloc(g, 0);
    g->sct_rot_reg = qg_alloc(g, -1);
  }
  for (int r = 0; r < g->nred; r++) {
    g->red_home[r] = qg_alloc(g, -1);
    g->red_addr[r] = qg_alloc(g, 0);
    g->loc[g->nloc] = g->red_obj[r];
    g->loc_reg[g->nloc++] = g->red_home[r];
  }
  qg_cse_select(g);
  return cnt;
}

// 本体を、使わない木として読む（今のスコープの子にしない。繰り返しの変数を int で宣言しておく）。
// ob_range は字句をつなぎ替えるので、写しを読む（元の字句は後で CPU のループに使う）
static Node *qg_parse_body(QGen *g, Token *body, Token *end, Token *vtok, Token *xtok, const char *wtext) {
  Token head = {0}, *tc = &head;
  for (Token *t = body; t != end; t = t->next) {
    Token *cp = calloc(1, sizeof(Token));
    *cp = *t;
    tc = tc->next = cp;
  }
  tc->next = omp_tokenize("");

  Scope *saved = scope;
  enter_isolated_scope();
  qg_declare_lane(vtok, &g->lane[0]);
  if (xtok) {
    qg_declare_lane(xtok, &g->lane[1]);
    Token *r;
    g->wnode = assign(&r, omp_tokenize(wtext));
    add_type(g->wnode);
  }
  Token *rest;
  Node *node = stmt(&rest, head.next, NULL);
  g->body_scope = scope;
  leave_scope();
  scope = saved;
  return node;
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
static void qg_receive(QGen *g) {
  for (int j = 0; j < g->narr; j++)
    if (g->arr_ro[j]) {
      qg_raw(g, "nop ; ldtmu1");
      qg_set(g, "mov", g->arr_pin[j], "r4");
      g->arr_val[j] = g->arr_pin[j];
      g->nmem++;
    }
  qg_request(g, g->nextoff_reg);
}

typedef struct {
  int narr, nsc, ncst, nred, ngat, nsct;
} QgCounts;

static QgCounts qg_counts(const QGen *g) {
  return (QgCounts){g->narr, g->nsc, g->ncst, g->nred, g->ngat, g->nsct};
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
static void qg_prologue(QGen *g, int cnt, int one) {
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
static void qg_epilogue(QGen *g, int cnt, int one) {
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

// 命令を並べ替えて機械語に。並べ替えたもの（*text を差し替える）が組み立てられなければ -1
static int qg_assemble_scheduled(char **text, uint32_t **words, char *err, size_t errlen) {
  if (getenv("SLIMCC_QPU_NO_SCHED"))
    return -1;
  char *rf = getenv("SLIMCC_QPU_NO_REGFILE") ? NULL : qg_regfiles(*text);
  char *sc = qg_schedule(rf ? rf : *text);
  free(rf);
  char *fd = sc && !getenv("SLIMCC_QPU_NO_DELAY") ? qg_fill_delay(sc) : NULL;
  if (fd) {
    free(sc);
    sc = fd;
  }
  int n = sc ? qpu_asm(sc, words, err, errlen) : -1;
  if (n >= 0) {
    free(*text);
    *text = sc;
    return n;
  }
  if (getenv("SLIMCC_QPU_DUMP"))
    fprintf(stderr, "---- QPU: the reordered code did not assemble (%s)\n%s", err, sc ? sc : "");
  free(sc);
  return -1;
}

// ランタイム（__monocs_omp_target）に渡す引数の並びと、形の印（QpuLoop の shape・red）
static void qg_describe(QGen *g, int body_ops, QpuLoop *res) {
  res->narr = g->narr;
  res->nsc = g->nsc;
  res->nred = g->nred;
  OmpStr a = {0};
  int na = 0;
  for (int j = 0; j < g->narr; j++) {
    omp_addf(&a, "%s%s", na++ ? ", " : "", g->arr_key[j]);
    if (g->arr_written[j])
      res->shape |= 1u << j;
    if (g->arr_ro[j])
      res->red |= 1u << (16 + j);     // TMU で読む（書く配列と重なれば CPU で: ランタイムが調べる）
  }
  for (int k = 0; k < g->nsc; k++)
    omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->sc_tok[k]->len, g->sc_tok[k]->loc);
  for (int r = 0; r < g->nred; r++) {
    res->red |= (unsigned)(g->red_op[r] | g->red_float[r] << 3) << (4 * r);
    omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->red_tok[r]->len, g->red_tok[r]->loc);
  }
  if (g->lane_small)
    res->red |= 1u << 24;
  for (int k = 0; k < g->ngat; k++)
    omp_addf(&a, "%s%s", na++ ? ", " : "", g->gat_args[k]);
  for (int k = 0; k < g->nsct; k++)
    omp_addf(&a, "%s%s", na++ ? ", " : "", g->sct_args[k]);
  if (!na)
    omp_add(&a, "0");
  res->args = a.p;
  int ops = g->has_loop ? 1023 : MIN(body_ops, 1023);
  res->shape |= (unsigned)ops << 8 | (unsigned)MIN(g->nmem, 255) << 18 | (unsigned)g->ngat << 26 |
                (unsigned)g->nsct << 30;
}

static void qg_destroy(QGen *g) {
  free(g->text.p);
  for (int j = 0; j < g->narr; j++)
    free(g->arr_key[j]);
  for (int k = 0; k < g->ngat; k++)
    free(g->gat_args[k]);
  for (int k = 0; k < g->nsct; k++)
    free(g->sct_args[k]);
  for (int i = 0; i < g->ncsek; i++)
    free(g->csek[i]);
  free(g);
}

// 本体を 2 回生成する（1 回目は使うものを見つけるだけ）。出せなければ g->why
static void qg_gen_body(QGen *g, Node *node, int *cnt, int *one) {
  bool two = g->dims == 2;
  *cnt = qg_fixed_regs(g, two);
  *one = two ? qg_const(g, 1) : -1;
  for (int k = 0; k < g->red->n; k++)
    if (!g->why && (!strcmp(g->red->op[k], "&&") || !strcmp(g->red->op[k], "||")))
      qg_fail(g, "this reduction (not on the GPU)");
  if (!g->why && !getenv("SLIMCC_QPU_NO_CSE")) {
    qg_cse_count(g, node);
    qg_cse_select(g);
  }
  if (!g->why)
    qg_stmts(g, node, QG_ALL);

  if (!g->why) {
    QgCounts before = qg_counts(g);
    *cnt = qg_second_pass(g, two);
    *one = two ? qg_const(g, 1) : -1;
    qg_receive(g);
    qg_stmts(g, node, QG_ALL);
    QgCounts after = qg_counts(g);
    if (!g->why && memcmp(&before, &after, sizeof before))
      qg_fail(g, "internal error in the GPU code: the second pass differs");
  }

  bool wrote = g->nred > 0 || g->nsct > 0;
  for (int j = 0; j < g->narr; j++)
    wrote |= g->arr_written[j];
  if (!g->why && !wrote)
    qg_fail(g, "the loop writes no array");
}

// 前置き・本体・後ろをつないだアセンブリ
static char *qg_whole_text(QGen *g, int cnt, int one) {
  OmpStr body = g->text;
  int body_last_w = g->last_w;
  g->text = (OmpStr){0};
  g->last_w = -1;
  qg_prologue(g, cnt, one);
  OmpStr s = g->text;
  g->text = (OmpStr){0};
  g->last_w = body_last_w;
  qg_epilogue(g, cnt, one);
  omp_add(&s, body.p ? body.p : "");
  omp_add(&s, g->text.p);
  free(body.p);
  return s.p;
}

// ループの本体（字句 body〜end）を QPU の機械語に。vtok は繰り返しの変数（int）。collapse(2) なら内側の
// 変数 xtok と内側の数の式 wtext も
QpuLoop qg_compile(Token *body, Token *end, Token *vtok, Token *xtok, const char *wtext, OmpClauses *c) {
  QpuLoop res = {0};
  res.why = qg_prescan(body, end);
  if (res.why)
    return res;

  QGen *g = calloc(1, sizeof(QGen));
  g->dims = xtok ? 2 : 1;
  g->last_w = -1;
  g->flags_mask = -1;
  g->red = &c->red;
  g->priv = &c->priv;
  g->cl = c;
  g->dummy_reg = -1;
  Node *node = qg_parse_body(g, body, end, vtok, xtok, wtext);

  int cnt, one;
  qg_gen_body(g, node, &cnt, &one);
  if (g->why) {
    res.why = g->why;
    qg_destroy(g);
    return res;
  }
  int body_ops = g->nops;
  char *text = qg_whole_text(g, cnt, one);

  uint32_t *words;
  char err[160];
  int n = qg_assemble_scheduled(&text, &words, err, sizeof err);
  if (getenv("SLIMCC_QPU_DUMP"))
    fprintf(stderr, "---- QPU (%s:%d)\n%s----\n", vtok->file->name, vtok->line_no, text);
  if (n < 0)
    n = qpu_asm(text, &words, err, sizeof err);
  free(text);
  if (n < 0) {
    // ここに来るのはこの変換の誤り。CPU で動かす
    res.why = arena_format(&ast_arena, "internal error in the GPU code: %s", err);
  } else {
    OmpStr w = {0};
    for (int k = 0; k < 2 * n; k++)
      omp_addf(&w, "%s0x%xU", k ? ", " : "", words[k]);
    free(words);
    res.words = w.p;
    res.ncode = n;
    qg_describe(g, body_ops, &res);
  }
  qg_destroy(g);
  return res;
}
