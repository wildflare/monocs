// ---- #pragma omp target のループを GPU（VideoCore IV の QPU）の機械語にする（2026-12-04。段階 2・4）----
// omp.inc から取り込む。ループの本体を木に読み、次の形だけなら QPU のアセンブリを作り、コンパイルの時点で
// 機械語にする（cc/qpu_asm.c = lib/qpu/qpu_asm.c）。どこで動かすか（GPU か CPU か）は実行のときに
// ランタイム（os/libc/omp.c の __monocs_omp_target）が決める。直せないループは CPU で動く（理由は
// MONOCS_OMP_REPORT=1 で出る）。
//   for (int I = LB; I < UB; I++)（<= も。++I・I += 1 も）。collapse(2) なら、その本体が
//   for (int X = 0; X < W; X++) BODY だけで（W は定数か外の変数）、16 の要素に X を並べる（行をまたぐ）
//   本体: 宣言・代入・複合代入・++・--・if・else・for・while・do・break・continue
//   読み書き: 外の配列・ポインタ P の P[添字]（要素は 4 バイトの float・int・unsigned）。添字は I（collapse(2)
//     なら Y * W + X）に定数か外の int の変数を足し引きしたもの（16 の要素で続いた番地になる形）。外の変数は
//     読むだけ（reduction・private を除く）。本体の中で宣言した変数、I・X・Y そのもの（int）
//   計算: float の + - * と単項の -、int・unsigned の + - & | ^ ~ << >> と 2 のべき乗の定数の掛け算、
//     int → float、float → int、比較、! && ||、?:。double は「float を double にして + - * し、すぐ float に
//     戻す」形だけ（double で計算して float に丸めたものは float の計算と同じ。Figueroa の二重丸めの結果）
//   reduction（+ * min max & | ^。* は float だけ、& | ^ は int だけ）と private の変数
// 1 つの QPU は 16 回分の繰り返しを 16 の要素で計算する。q 番目の QPU は 16 回分の塊 q、q + nqpu、… を受け持つ。
// 配列ごとに DMA で VPM の 1 行（QPU ごとに別。qpu_num 行目）に読み、計算し、VPM から DMA で書き出す。
// 要素ごとに道が分かれるところ（if・ループ）は「動いている要素」のマスク（-1・0）を持ち、変数・配列への書き込みを
// マスクで条件付きにする（.ifnz）。ループは、まだ回っている要素がなくなるまで回る。

int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen);   // cc/qpu_asm.c

#define QG_MAX_ARR 8
#define QG_MAX_SC 16
#define QG_MAX_CST 24
#define QG_MAX_LOC 64
#define QG_MAX_RED 4
#define QG_MAX_TEMP 256
#define QG_MAX_LOOP 16
#define QG_MAX_GAT 4

// レジスタの番号: 0〜31 = ra0〜ra31、32〜63 = rb0〜rb31、64〜67 = r0〜r3（アキュムレーター）
enum { QG_ACC = 64, QG_ALL = -2, QG_IMM = 128 };   // QG_IMM + 0〜47: 小さな即値（B の読み出しの枠を使う）
enum { OWN_FREE, OWN_FIXED, OWN_TEMP, OWN_CACHE };
// 要素ごとの条件（フラグ）: Z が立つ、Z が立たない、N が立つ、N が立たない
typedef enum { P_Z, P_NZ, P_N, P_NN } QPred;

typedef struct {
  int loop, iter;           // まだ回っている要素、この回をまだ続ける要素（break・continue がなければ同じ）
} QLoop;

typedef struct {
  OmpStr text;              // 本体のアセンブリ
  const char *why;          // 直せない理由
  int dims;                 // 1、collapse(2) なら 2
  Obj *lane[2];             // I（collapse(2) なら Y）、X
  int lane_reg[2];
  Node *wnode;              // collapse(2) の W
  unsigned char owner[68];      // regfile 64 個とアキュムレーター r0〜r3（r0 は写しの作業用で取らない）
  size_t last_off;              // 最後の命令の行の始め（g->text の中）
  int last_dst;                 // 最後の命令の書き先（書き換えてよい命令のときだけ。ほかは -1）
  int temps[QG_MAX_TEMP];
  int ntemps;
  bool toggle;
  int last_w;               // 直前の命令が書いた regfile（すぐ次で読めない）。なければ -1
  int flags_mask;           // フラグが今「このマスクの 0 の要素で Z」を表しているレジスタ（-1: わからない）
  int nlabel;
  int narr;
  char *arr_key[QG_MAX_ARR];   // C の式（"(void *)((P) + (ofs))"）。同じものは同じ流れ
  int arr_reg[QG_MAX_ARR];
  int arr_val[QG_MAX_ARR];     // この塊で読んだ・書いた値（なければ -1）
  bool arr_written[QG_MAX_ARR];
  int nsc;
  Obj *sc[QG_MAX_SC];
  Token *sc_tok[QG_MAX_SC];
  int sc_reg[QG_MAX_SC];
  int ncst;
  uint32_t cst[QG_MAX_CST];
  int cst_reg[QG_MAX_CST];
  int nloc;
  Obj *loc[QG_MAX_LOC];
  int loc_reg[QG_MAX_LOC];
  // reduction・private（名前は節から。Obj は本体で初めて見たとき）
  OmpVars *red, *priv;
  int nred;
  Obj *red_obj[QG_MAX_RED];
  Token *red_tok[QG_MAX_RED];
  int red_op[QG_MAX_RED];      // 0 + 1 * 2 min 3 max 4 & 5 | 6 ^
  int red_home[QG_MAX_RED], red_addr[QG_MAX_RED];
  bool red_float[QG_MAX_RED];
  // ばらばらの番地からの読み出し（P[k[i]] など。TMU）: 配列ごとに先頭のバスアドレスのユニフォーム
  int ngat;
  Obj *gat_obj[QG_MAX_GAT];
  int gat_reg[QG_MAX_GAT];
  char *gat_args[QG_MAX_GAT];  // 引数の C の文字列（先頭、ARM のキャッシュを書き出す範囲の始めと大きさ）
  OmpClauses *cl;
  QLoop loops[QG_MAX_LOOP];
  int nloops;
  bool has_loop;
  Scope *body_scope;        // 本体の中で宣言した変数を見分ける
  int setup_dmald, setup_vpmrd, setup_vpmwr, setup_dmast, stride_reg, astep_reg, w_reg;
  int nops, nmem;           // 16 回分の塊ごとの演算の命令の数、DMA の読み書きの数（ランタイムが GPU か CPU かを決める）
} QGen;

static const char *const qg_sfx[] = {".ifz", ".ifnz", ".ifn", ".ifnn"};

static QPred qg_pnot(QPred p) {
  return (QPred)(p ^ 1);
}

static const char *qg_name(int r) {
  static const char *const acc[] = {"r0", "r1", "r2", "r3"};
  static const char *const ra[] = {"ra0",  "ra1",  "ra2",  "ra3",  "ra4",  "ra5",  "ra6",  "ra7",
                                   "ra8",  "ra9",  "ra10", "ra11", "ra12", "ra13", "ra14", "ra15",
                                   "ra16", "ra17", "ra18", "ra19", "ra20", "ra21", "ra22", "ra23",
                                   "ra24", "ra25", "ra26", "ra27", "ra28", "ra29", "ra30", "ra31"};
  static const char *const rb[] = {"rb0",  "rb1",  "rb2",  "rb3",  "rb4",  "rb5",  "rb6",  "rb7",
                                   "rb8",  "rb9",  "rb10", "rb11", "rb12", "rb13", "rb14", "rb15",
                                   "rb16", "rb17", "rb18", "rb19", "rb20", "rb21", "rb22", "rb23",
                                   "rb24", "rb25", "rb26", "rb27", "rb28", "rb29", "rb30", "rb31"};
  if (r >= QG_IMM) {
    static char imm[48][16];
    int c = r - QG_IMM;
    if (c < 32)
      snprintf(imm[c], sizeof imm[c], "%d", c < 16 ? c : c - 32);
    else if (c < 40)
      snprintf(imm[c], sizeof imm[c], "%d.0", 1 << (c - 32));
    else
      snprintf(imm[c], sizeof imm[c], "%.8g", 1.0 / (256 >> (c - 40)));
    return imm[c];
  }
  if (r >= QG_ACC)
    return acc[r - QG_ACC];
  return r < 32 ? ra[r] : rb[r - 32];
}

static bool qg_fail(QGen *g, const char *why) {
  if (!g->why)
    g->why = why;
  return false;
}

// regfile を 1 つ取る（file: 0 = A、1 = B、-1 = 交互）。なければ -1
static int qg_alloc_own(QGen *g, int file, int own) {
  if (file < 0) {
    file = g->toggle;
    g->toggle = !g->toggle;
  }
  for (int k = 0; k < 2; k++, file = !file)
    for (int i = 0; i < 32; i++)
      if (g->owner[file * 32 + i] == OWN_FREE) {
        g->owner[file * 32 + i] = (unsigned char)own;
        if (own == OWN_TEMP && g->ntemps < QG_MAX_TEMP)
          g->temps[g->ntemps++] = file * 32 + i;
        return file * 32 + i;
      }
  qg_fail(g, "too many values for the GPU registers");
  return -1;
}

static int qg_alloc(QGen *g, int file) {
  return qg_alloc_own(g, file, OWN_FIXED);
}

// 一時の値: 空いていればアキュムレーター r1〜r3（すぐ次の命令でも読め、A・B の読み出しの枠も使わない）
static int qg_temp(QGen *g) {
  for (int r = QG_ACC + 1; r < QG_ACC + 4; r++)
    if (g->owner[r] == OWN_FREE) {
      g->owner[r] = OWN_TEMP;
      if (g->ntemps < QG_MAX_TEMP)
        g->temps[g->ntemps++] = r;
      return r;
    }
  return qg_alloc_own(g, -1, OWN_TEMP);
}

static void qg_free(QGen *g, int r) {
  if (r >= 0 && r < QG_ACC + 4 && r != QG_ACC)
    g->owner[r] = OWN_FREE;
}

// 式の子の値を使い終わった: アキュムレーターの一時の値は、すぐ返す（regfile のものは文の終わりに）
static void qg_consume(QGen *g, int r) {
  if (r > QG_ACC && r < QG_ACC + 4 && g->owner[r] == OWN_TEMP)
    g->owner[r] = OWN_FREE;
}

// 文の終わり: その文で取った一時のレジスタを返す（読んだ配列の値として残したものを除く）
static void qg_release(QGen *g, int mark) {
  for (int k = mark; k < g->ntemps; k++)
    if (g->owner[g->temps[k]] == OWN_TEMP)
      g->owner[g->temps[k]] = OWN_FREE;
  g->ntemps = mark;
}

static bool qg_is_rf(int r) {
  return r >= 0 && r < QG_ACC;
}

// 命令を 1 つ書く。直前の命令が書いた regfile を読むなら nop を挟む（QPU の決まり。qpu_asm も誤りにする）
static void qg_line(QGen *g, const char *line, int dst, const int *src, int nsrc) {
  bool hazard = false;
  for (int i = 0; i < nsrc; i++)
    if (qg_is_rf(src[i]) && src[i] == g->last_w)
      hazard = true;
  if (hazard)
    omp_add(&g->text, "nop\n");
  g->last_off = g->text.len;
  g->last_dst = -1;
  omp_add(&g->text, line);
  omp_add(&g->text, "\n");
  g->last_w = qg_is_rf(dst) ? dst : -1;
  if (dst >= 0 && dst == g->flags_mask)
    g->flags_mask = -1;
}

static void qg_raw(QGen *g, const char *line) {
  qg_line(g, line, -1, NULL, 0);
}

static void qg_label(QGen *g, const char *name) {
  omp_addf(&g->text, "%s:\n", name);
  g->flags_mask = -1;
}

// 2 つまでの入力の命令（cond は ".ifnz" など、なければ ""。setf でフラグも）。同じ側の regfile を 2 つ読むなら、
// a を r0 に写す。dst が -1 なら結果を捨てる
static void qg_op2(QGen *g, const char *op, const char *cond, bool setf, int dst, int a, int b) {
  if (a < 0 || (b < 0 && b != -1))
    return;
  int src[2] = {a, b};
  int n = b < 0 ? 1 : 2;
  // 即値は B の枠を使う: B の regfile か別の即値と一緒なら、片方を r0 に写す
  bool ai = a >= QG_IMM, bi = b >= QG_IMM, ab = qg_is_rf(a) && a >= 32, bb = qg_is_rf(b) && b >= 32;
  if (n == 2 && ((ai && bi && a != b) || (ai && bb) || (bi && ab))) {
    int c = bi ? a : a;    // 即値でないほう（両方が即値なら a）
    if (ai && bb)
      c = b;
    char line[64];
    snprintf(line, sizeof line, "mov r0, %s", qg_name(c));
    qg_line(g, line, QG_ACC, &c, 1);
    if (c == a)
      src[0] = a = QG_ACC;
    else
      src[1] = b = QG_ACC;
  } else if (n == 2 && qg_is_rf(a) && qg_is_rf(b) && a != b && (a < 32) == (b < 32)) {
    char line[64];
    snprintf(line, sizeof line, "mov r0, %s", qg_name(a));
    qg_line(g, line, QG_ACC, &a, 1);
    src[0] = a = QG_ACC;
  }
  if (strcmp(op, "mov"))
    g->nops++;
  char line[112];
  const char *d = dst < 0 ? "-" : qg_name(dst);
  if (n == 1)
    snprintf(line, sizeof line, "%s%s%s %s, %s", op, cond, setf ? ".setf" : "", d, qg_name(a));
  else
    snprintf(line, sizeof line, "%s%s%s %s, %s, %s", op, cond, setf ? ".setf" : "", d, qg_name(a), qg_name(b));
  qg_line(g, line, dst, src, n);
  if (setf)
    g->flags_mask = -1;
  else if (!*cond && dst >= 0)
    g->last_dst = dst;
}

// 直前の命令の書き先を home に替え、条件 cond を付ける（t = a + b の a + b を home に直接書く）。できなければ false
static bool qg_retarget(QGen *g, int v, int home, const char *cond) {
  if (v < 0 || v != g->last_dst || home == v || g->owner[v] != OWN_TEMP)
    return false;
  const char *line = g->text.p + g->last_off;
  const char *sp = strchr(line, ' '), *comma = sp ? strchr(sp, ',') : NULL;
  if (!sp || !comma)
    return false;
  // 入力に home があれば、条件付きでも同じ（読んでから書く）。ほかの命令の入力の hazard は、home の側で見直す
  OmpStr nl = {0};
  omp_addn(&nl, line, sp - line);
  omp_addf(&nl, "%s %s%s", cond, qg_name(home), comma);
  g->text.len = g->last_off;
  g->text.p[g->text.len] = '\0';
  omp_add(&g->text, nl.p);
  free(nl.p);
  g->last_w = qg_is_rf(home) ? home : -1;
  g->last_dst = -1;
  if (home == g->flags_mask)
    g->flags_mask = -1;
  qg_free(g, v);
  return true;
}

static void qg_op(QGen *g, const char *op, int dst, int a, int b) {
  qg_op2(g, op, "", false, dst, a, b);
}

// 前置きで作る定数（塊ごとには作り直さない）
// 小さな即値にできる値なら、その符号（qpu_asm の small_imm と同じ並び）。できなければ -1
static int qg_small_imm(uint32_t bits) {
  int32_t i = (int32_t)bits;
  if (i >= -16 && i <= 15)
    return i >= 0 ? i : 32 + i;
  for (int k = 0; k < 8; k++) {
    float f = (float)(1 << k), h = 1.0f / (float)(256 >> k);
    uint32_t fb, hb;
    memcpy(&fb, &f, 4);
    memcpy(&hb, &h, 4);
    if (bits == fb)
      return 32 + k;
    if (bits == hb)
      return 40 + k;
  }
  return -1;
}

static int qg_const(QGen *g, uint32_t bits) {
  int si = qg_small_imm(bits);
  if (si >= 0)
    return QG_IMM + si;
  for (int i = 0; i < g->ncst; i++)
    if (g->cst[i] == bits)
      return g->cst_reg[i];
  if (g->ncst == QG_MAX_CST)
    return qg_fail(g, "too many constants"), -1;
  int r = qg_alloc(g, 1);
  if (r < 0)
    return -1;
  g->cst[g->ncst] = bits;
  g->cst_reg[g->ncst++] = r;
  return r;
}

// フラグを「mask が 0 の要素で Z」にする（同じならそのまま）
static void qg_flags_of(QGen *g, int mask) {
  if (g->flags_mask == mask)
    return;
  qg_op2(g, "mov", "", true, -1, mask, -1);
  g->flags_mask = mask;
}

static bool qg_is_f32(Type *ty) {
  return ty->kind == TY_FLOAT;
}

static bool qg_is_i32(Type *ty) {
  return is_integer(ty) && ty->kind != TY_BOOL && ty->size == 4 && ty->kind != TY_BITINT;
}

static bool qg_scope_has(Scope *root, Obj *var) {
  for (Scope *sc = root; sc;) {
    for (Obj *v = sc->locals; v; v = v->next)
      if (v == var)
        return true;
    if (sc->children) {
      sc = sc->children;
      continue;
    }
    while (sc && sc != root && !sc->sibling_next)
      sc = sc->parent;
    if (!sc || sc == root)
      break;
    sc = sc->sibling_next;
  }
  return false;
}

static bool qg_is_body_local(QGen *g, Obj *var) {
  return qg_scope_has(g->body_scope, var);
}

static int qg_lane(QGen *g, Obj *v) {
  for (int d = 0; d < g->dims; d++)
    if (g->lane[d] == v)
      return d;
  return -1;
}

static Node *qg_strip_int_casts(Node *n) {
  add_type(n);
  while (n->kind == ND_CAST && is_integer(n->ty) && is_integer(n->m.lhs->ty) && n->ty->size >= 4 &&
         n->m.lhs->ty->size >= 4)
    n = n->m.lhs;
  return n;
}

// 名前が節（reduction・private）にあるか。あれば番号
static int qg_in_vars(OmpVars *vs, Token *name) {
  if (!vs)
    return -1;
  for (int k = 0; k < vs->n; k++)
    if (vs->names[k]->len == name->len && !memcmp(vs->names[k]->loc, name->loc, name->len))
      return k;
  return -1;
}

// 外の変数が reduction・private か（本体の変数・繰り返しの変数は違う）
static int qg_red_index(QGen *g, Node *n) {
  if (qg_is_body_local(g, n->m.var) || qg_lane(g, n->m.var) >= 0)
    return -1;
  return qg_in_vars(g->red, n->tok);
}

static bool qg_is_priv(QGen *g, Node *n) {
  return !qg_is_body_local(g, n->m.var) && qg_lane(g, n->m.var) < 0 && qg_in_vars(g->priv, n->tok) >= 0;
}

// 同じ値か（W の照合: 同じ定数か、同じ変数）
static bool qg_same(Node *a, Node *b) {
  a = qg_strip_int_casts(a);
  b = qg_strip_int_casts(b);
  int64_t x, y;
  if (is_const_expr(a, &x) && is_const_expr(b, &y))
    return x == y;
  return a->kind == ND_VAR && b->kind == ND_VAR && a->m.var == b->m.var;
}

// 添字の 1 次式: lane[0]・lane[1] の係数、Y * W の数、定数、外の変数の項
typedef struct {
  int64_t lane[2], yw, c0;
  int nv;
  Node *var[4];
  int64_t vc[4];
  bool bad;
} QLin;

static void qg_lin(QGen *g, Node *n, int64_t mul, QLin *L) {
  if (L->bad)
    return;
  add_type(n);
  n = qg_strip_int_casts(n);
  int64_t v;
  if (!is_integer(n->ty)) {
    L->bad = true;
    return;
  }
  if (is_const_expr(n, &v)) {
    L->c0 += mul * v;
    return;
  }
  switch (n->kind) {
  case ND_VAR: {
    int d = qg_lane(g, n->m.var);
    if (d >= 0) {
      L->lane[d] += mul;
      return;
    }
    if (qg_is_body_local(g, n->m.var) || !qg_is_i32(n->m.var->ty) || qg_red_index(g, n) >= 0 || qg_is_priv(g, n))
      break;
    for (int k = 0; k < L->nv; k++)
      if (L->var[k]->m.var == n->m.var) {
        L->vc[k] += mul;
        return;
      }
    if (L->nv == 4)
      break;
    L->var[L->nv] = n;
    L->vc[L->nv++] = mul;
    return;
  }
  case ND_ADD:
    qg_lin(g, n->m.lhs, mul, L);
    qg_lin(g, n->m.rhs, mul, L);
    return;
  case ND_SUB:
    qg_lin(g, n->m.lhs, mul, L);
    qg_lin(g, n->m.rhs, -mul, L);
    return;
  case ND_NEG:
    qg_lin(g, n->m.lhs, -mul, L);
    return;
  case ND_MUL: {
    if (is_const_expr(n->m.rhs, &v)) {
      qg_lin(g, n->m.lhs, mul * v, L);
      return;
    }
    if (is_const_expr(n->m.lhs, &v)) {
      qg_lin(g, n->m.rhs, mul * v, L);
      return;
    }
    // Y * W（W は collapse(2) の内側の数）
    Node *a = qg_strip_int_casts(n->m.lhs), *b = qg_strip_int_casts(n->m.rhs);
    if (g->dims == 2 && a->kind == ND_VAR && a->m.var == g->lane[0] && qg_same(b, g->wnode)) {
      L->yw += mul;
      return;
    }
    if (g->dims == 2 && b->kind == ND_VAR && b->m.var == g->lane[0] && qg_same(a, g->wnode)) {
      L->yw += mul;
      return;
    }
    break;
  }
  default:
    break;
  }
  L->bad = true;
}

#define QG_INDEX_MSG "the GPU reads and writes only P[i + c] (with collapse(2), P[y * W + x + c])"

// P[添字] の番地（ND_ADD(P, 添字 * 4)）なら流れの番号、そうでなければ -1
static int qg_index(QGen *g, Node *addr, Type *elem) {
  if (!(qg_is_f32(elem) || qg_is_i32(elem)))
    return qg_fail(g, "the GPU reads and writes only 4-byte float, int and unsigned elements"), -1;
  if (addr->kind != ND_ADD)
    return qg_fail(g, QG_INDEX_MSG), -1;
  Node *base = addr->m.lhs, *ofs = addr->m.rhs;
  add_type(base);
  add_type(ofs);
  if (base->ty->kind != TY_PTR && base->ty->kind != TY_ARRAY) {
    Node *t = base;
    base = ofs;
    ofs = t;
  }
  while (base->kind == ND_CAST && base->ty->kind == TY_PTR && base->m.lhs->ty->kind == TY_ARRAY)
    base = base->m.lhs;
  int64_t scale = 0;
  if (ofs->kind == ND_MUL && is_const_expr(ofs->m.rhs, &scale))
    ofs = ofs->m.lhs;
  else if (ofs->kind == ND_MUL && is_const_expr(ofs->m.lhs, &scale))
    ofs = ofs->m.rhs;
  else
    scale = 1;
  if (base->kind != ND_VAR || qg_is_body_local(g, base->m.var) || qg_lane(g, base->m.var) >= 0 || scale != 4 ||
      !(base->ty->kind == TY_PTR || base->ty->kind == TY_ARRAY))
    return qg_fail(g, QG_INDEX_MSG), -1;
  QLin L = {0};
  qg_lin(g, ofs, 1, &L);
  // 16 の要素で続いた番地: 1 次元は I の係数 1、collapse(2) は X の係数 1 で Y の係数が W
  bool ok = !L.bad;
  if (ok && g->dims == 1)
    ok = L.lane[0] == 1 && L.yw == 0;
  if (ok && g->dims == 2) {
    int64_t wv;
    if (is_const_expr(g->wnode, &wv))
      ok = L.lane[1] == 1 && L.lane[0] + L.yw * wv == wv;
    else
      ok = L.lane[1] == 1 && L.lane[0] == 0 && L.yw == 1;
  }
  if (!ok)
    return qg_fail(g, QG_INDEX_MSG), -1;
  OmpStr k = {0};
  omp_addf(&k, "(void *)((%.*s) + (%lldLL", base->tok->len, base->tok->loc, (long long)L.c0);
  for (int t = 0; t < L.nv; t++)
    omp_addf(&k, " + (%lldLL) * (%.*s)", (long long)L.vc[t], L.var[t]->tok->len, L.var[t]->tok->loc);
  omp_add(&k, "))");
  for (int j = 0; j < g->narr; j++)
    if (!strcmp(g->arr_key[j], k.p)) {
      free(k.p);
      return j;
    }
  if (g->narr == QG_MAX_ARR) {
    free(k.p);
    return qg_fail(g, "too many arrays"), -1;
  }
  int j = g->narr++;
  g->arr_key[j] = k.p;
  g->arr_reg[j] = qg_alloc(g, 0);
  g->arr_val[j] = -1;
  return g->arr_reg[j] < 0 ? -1 : j;
}

// 道が合わさるところ: 読んだ配列の値は使わない（片方の道でしか読んでいないかもしれない）
static void qg_forget_arrays(QGen *g) {
  for (int k = 0; k < g->narr; k++) {
    int r = g->arr_val[k];
    if (r >= 0 && g->owner[r] == OWN_CACHE) {
      g->owner[r] = OWN_TEMP;      // 今の文が使い終わったら返す
      if (g->ntemps < QG_MAX_TEMP)
        g->temps[g->ntemps++] = r;
    }
    g->arr_val[k] = -1;
  }
}

static int qg_load(QGen *g, int j) {
  if (g->arr_val[j] >= 0)
    return g->arr_val[j];
  int dst = qg_alloc_own(g, -1, OWN_CACHE);
  if (dst < 0)
    return -1;
  g->nmem++;
  char line[64];
  int s;
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_dmald));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vr_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "mov -, vr_wait");
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_vpmrd));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  snprintf(line, sizeof line, "mov %s, vpm", qg_name(dst));
  qg_line(g, line, dst, NULL, 0);
  g->arr_val[j] = dst;
  return dst;
}

static int qg_expr(QGen *g, Node *n, int cur);
static void qg_flags_of(QGen *g, int mask);

// ばらばらの番地からの読み出し P[添字]（添字は要素ごとに違ってよい int）。TMU で 16 の要素の番地を一度に読む。
// P は外の配列か、map(to: P[lo:len]) を付けたポインタ（GPU に渡す前に、ARM のキャッシュをその範囲で書き出す）
static int qg_gather(QGen *g, Node *addr, Type *elem, int cur) {
  if (!(qg_is_f32(elem) || qg_is_i32(elem)) || addr->kind != ND_ADD)
    return qg_fail(g, QG_INDEX_MSG), -1;
  Node *base = addr->m.lhs, *ofs = addr->m.rhs;
  add_type(base);
  add_type(ofs);
  if (base->ty->kind != TY_PTR && base->ty->kind != TY_ARRAY) {
    Node *t = base;
    base = ofs;
    ofs = t;
  }
  while (base->kind == ND_CAST && base->ty->kind == TY_PTR && base->m.lhs->ty->kind == TY_ARRAY)
    base = base->m.lhs;
  int64_t scale = 0;
  if (ofs->kind == ND_MUL && is_const_expr(ofs->m.rhs, &scale))
    ofs = ofs->m.lhs;
  else if (ofs->kind == ND_MUL && is_const_expr(ofs->m.lhs, &scale))
    ofs = ofs->m.rhs;
  ofs = qg_strip_int_casts(ofs);
  if (base->kind != ND_VAR || qg_is_body_local(g, base->m.var) || qg_lane(g, base->m.var) >= 0 || scale != 4 ||
      !qg_is_i32(ofs->ty))
    return qg_fail(g, QG_INDEX_MSG), -1;
  Obj *v = base->m.var;
  int k = 0;
  while (k < g->ngat && g->gat_obj[k] != v)
    k++;
  if (k == g->ngat) {
    if (k == QG_MAX_GAT)
      return qg_fail(g, "too many arrays read at scattered indexes"), -1;
    Token *nt = base->tok;
    OmpStr a = {0};
    if (v->ty->kind == TY_ARRAY) {
      omp_addf(&a, "(void *)(%.*s), (void *)(%.*s), (void *)(unsigned long)sizeof(%.*s)", nt->len, nt->loc, nt->len,
               nt->loc, nt->len, nt->loc);
    } else {
      int m = -1;
      for (int t = 0; g->cl && t < g->cl->nmap; t++)
        if (g->cl->map_len[t] && g->cl->map_name[t]->len == nt->len && !memcmp(g->cl->map_name[t]->loc, nt->loc, nt->len))
          m = t;
      if (m < 0)
        return qg_fail(g, "reading a pointer at scattered indexes needs map(to: P[0:n]) (the GPU must know the range)"),
               -1;
      omp_addf(&a, "(void *)(%.*s), (void *)((%.*s) + (%s)), (void *)(unsigned long)((%s) * sizeof(*(%.*s)))", nt->len,
               nt->loc, nt->len, nt->loc, g->cl->map_lo[m], g->cl->map_len[m], nt->len, nt->loc);
    }
    g->gat_obj[k] = v;
    g->gat_args[k] = a.p;
    g->gat_reg[k] = qg_alloc(g, 1);
    g->ngat++;
    if (g->gat_reg[k] < 0)
      return -1;
  }
  int ii = qg_expr(g, ofs, cur);
  int idx = qg_temp(g);
  if (ii < 0 || idx < 0)
    return -1;
  qg_op(g, "mov", idx, ii, -1);
  qg_consume(g, ii);
  if (cur != QG_ALL) {           // 動いていない要素は 0 番目を読む（でたらめな番地を読まない）
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifz", false, idx, QG_IMM + 0, -1);
  }
  qg_op(g, "shl", idx, idx, QG_IMM + 2);
  qg_op(g, "add", idx, idx, g->gat_reg[k]);
  char line[64];
  snprintf(line, sizeof line, "mov tmu0_s, %s", qg_name(idx));
  qg_line(g, line, -1, &idx, 1);
  qg_consume(g, idx);
  qg_raw(g, "nop ; ldtmu0");
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  snprintf(line, sizeof line, "mov %s, r4", qg_name(dst));
  qg_line(g, line, dst, NULL, 0);
  g->nmem++;
  return dst;
}

// cur のマスクの要素だけ書く（cur が QG_ALL なら全部）。v は書く値
static void qg_store(QGen *g, int j, int v, int cur) {
  if (cur != QG_ALL) {
    // 動いていない要素には今の値を書き戻す
    int old = qg_load(g, j);
    int m = qg_temp(g);
    if (old < 0 || m < 0)
      return;
    qg_op(g, "mov", m, old, -1);
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifnz", false, m, v, -1);
    v = m;
  }
  g->nmem++;
  char line[64];
  int s;
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "mov -, vw_wait");
  // 別の名前の配列が同じメモリを指すかもしれないので、ほかの配列の読んだ値は読み直す
  qg_forget_arrays(g);
  g->arr_written[j] = true;
  if (qg_is_rf(v) && g->owner[v] == OWN_TEMP) {
    g->owner[v] = OWN_CACHE;
    g->arr_val[j] = v;
  }
}

static int qg_expr(QGen *g, Node *n, int cur);

// float にしてから double の + - * をし、すぐ float に戻す形の、double の側（float の値として返す）
static int qg_f64_as_f32(QGen *g, Node *n, int cur) {
  FPVal fv;
  if (n->ty->kind == TY_DOUBLE && is_const_fp(n, &fv)) {
    double d;
    memcpy(&d, &fv.chunk[0], 8);
    float f = (float)d;
    if ((double)f != d && !(d != d))
      return qg_fail(g, "double constants that are not exact in float (write 1.5f)"), -1;
    uint32_t bits;
    memcpy(&bits, &f, 4);
    return qg_const(g, bits);
  }
  if (n->kind == ND_CAST && n->ty->kind == TY_DOUBLE && qg_is_f32(n->m.lhs->ty))
    return qg_expr(g, n->m.lhs, cur);
  return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
}

static int qg_binop(QGen *g, const char *op, int a, int b) {
  if (a < 0 || b < 0)
    return -1;
  qg_consume(g, a);
  qg_consume(g, b);
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, b);
  return dst;
}

static int qg_unop(QGen *g, const char *op, int a) {
  if (a < 0)
    return -1;
  qg_consume(g, a);
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, -1);
  return dst;
}

static int qg_local(QGen *g, Obj *v) {
  for (int i = 0; i < g->nloc; i++)
    if (g->loc[i] == v)
      return i;
  return -1;
}

// 本体の変数・private・reduction の変数の置き場所（なければ作る）
static int qg_home(QGen *g, Obj *v) {
  int i = qg_local(g, v);
  if (i >= 0)
    return g->loc_reg[i];
  if (g->nloc == QG_MAX_LOC)
    return qg_fail(g, "too many variables"), -1;
  // int（数・添字）は A に: 即値・外の変数（B）と一緒に読めることが多い。float は交互に（2 つの変数どうしの演算）
  int r = qg_alloc(g, qg_is_f32(v->ty) ? -1 : 0);
  if (r < 0)
    return -1;
  g->loc[g->nloc] = v;
  g->loc_reg[g->nloc++] = r;
  return r;
}

// reduction の変数を初めて見たとき（置き場所を作り、前置きで初めの値にする）
static int qg_red_var(QGen *g, Node *n, int k) {
  Obj *v = n->m.var;
  for (int r = 0; r < g->nred; r++)
    if (g->red_obj[r] == v)
      return g->red_home[r];
  const char *op = g->red->op[k];
  bool f = qg_is_f32(v->ty);
  if (!f && !qg_is_i32(v->ty))
    return qg_fail(g, "the GPU reduces only float, int and unsigned"), -1;
  int code = !strcmp(op, "+") || !strcmp(op, "-") ? 0 : !strcmp(op, "*") ? 1 : !strcmp(op, "min") ? 2
             : !strcmp(op, "max") ? 3 : !strcmp(op, "&") ? 4 : !strcmp(op, "|") ? 5 : !strcmp(op, "^") ? 6 : -1;
  if (code < 0 || (code == 1 && !f) || (code >= 4 && f) || (code >= 2 && code <= 3 && v->ty->is_unsigned))
    return qg_fail(g, "this reduction (not on the GPU)"), -1;
  if (g->nred == QG_MAX_RED)
    return qg_fail(g, "too many reductions"), -1;
  int r = g->nred++;
  g->red_obj[r] = v;
  g->red_tok[r] = n->tok;
  g->red_op[r] = code;
  g->red_float[r] = f;
  g->red_home[r] = qg_home(g, v);
  g->red_addr[r] = qg_alloc(g, 0);
  return g->red_home[r];
}

static uint32_t qg_red_identity(int code, bool f) {
  switch (code) {
  case 1: return 0x3f800000u;                    // 1.0f
  case 2: return f ? 0x7f800000u : 0x7fffffffu;  // +inf、INT_MAX
  case 3: return f ? 0xff800000u : 0x80000000u;  // -inf、INT_MIN
  case 4: return 0xffffffffu;
  default: return 0;
  }
}

static int qg_var(QGen *g, Node *n) {
  Obj *v = n->m.var;
  int d = qg_lane(g, v);
  if (d >= 0)
    return g->lane_reg[d];
  if (qg_is_body_local(g, v) || qg_is_priv(g, n)) {
    int i = qg_local(g, v);
    if (i < 0)
      return qg_fail(g, "a variable is read before it is set"), -1;
    return g->loc_reg[i];
  }
  int k = qg_red_index(g, n);
  if (k >= 0)
    return qg_red_var(g, n, k);
  if (!(qg_is_f32(v->ty) || qg_is_i32(v->ty)) || (v->ty->qual & Q_VOLATILE))
    return qg_fail(g, "the GPU reads only float, int and unsigned variables from outside the loop"), -1;
  for (int s = 0; s < g->nsc; s++)
    if (g->sc[s] == v)
      return g->sc_reg[s];
  if (g->nsc == QG_MAX_SC)
    return qg_fail(g, "too many variables from outside the loop"), -1;
  int s = g->nsc++;
  g->sc[s] = v;
  g->sc_tok[s] = n->tok;
  g->sc_reg[s] = qg_alloc(g, 1);
  return g->sc_reg[s];
}

// 2 の何乗か（でなければ -1）
static int qg_log2(int64_t v) {
  if (v <= 0 || (v & (v - 1)))
    return -1;
  int k = 0;
  while (v > 1)
    v >>= 1, k++;
  return k;
}

// SFU（特別な関数の装置）: reg に書くと、2 命令後に r4 に結果（1/x・1/√x。近い値）。x は返さない
static int qg_sfu(QGen *g, const char *reg, int x) {
  if (x < 0)
    return -1;
  char line[64];
  snprintf(line, sizeof line, "mov %s, %s", reg, qg_name(x));
  qg_line(g, line, -1, &x, 1);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  int t = qg_temp(g);
  if (t < 0)
    return -1;
  snprintf(line, sizeof line, "mov %s, r4", qg_name(t));
  qg_line(g, line, t, NULL, 0);
  g->nops += 4;
  return t;
}

// 1/b: SFU の近い値を Newton 法で 1 回直す（r = r * (2 - b * r)）。0 で割ると NaN（C は inf）
static int qg_recip(QGen *g, int b) {
  if (b < 0)
    return -1;
  int r = qg_sfu(g, "sfu_recip", b);
  if (r < 0)
    return -1;
  int e = qg_temp(g);
  if (e < 0)
    return -1;
  qg_op(g, "fmul", e, b, r);
  qg_op(g, "fsub", e, qg_const(g, 0x40000000u), e);    // 2.0
  qg_op(g, "fmul", r, r, e);
  qg_consume(g, e);
  return r;
}

// √x = x * (1/√x)。1/√x は SFU の近い値を Newton 法で 1 回直す（y = y * (1.5 - x/2 * y * y)）。x が 0 なら 0
static int qg_sqrt(QGen *g, int x) {
  if (x < 0)
    return -1;
  int keep = qg_temp(g);
  if (keep < 0)
    return -1;
  qg_op(g, "mov", keep, x, -1);
  qg_consume(g, x);
  int y = qg_sfu(g, "sfu_recipsqrt", keep);
  int t = qg_temp(g);
  if (y < 0 || t < 0)
    return -1;
  qg_op(g, "fmul", t, y, y);
  qg_op(g, "fmul", t, t, keep);
  qg_op(g, "fmul", t, t, qg_const(g, 0x3f000000u));     // 0.5
  qg_op(g, "fsub", t, qg_const(g, 0x3fc00000u), t);     // 1.5
  qg_op(g, "fmul", y, y, t);
  // s = x * y を、残りで 1 回直す: s += (y / 2) * (x - s * s)
  int sres = qg_temp(g);
  if (sres < 0)
    return -1;
  qg_op(g, "fmul", sres, y, keep);
  qg_op(g, "fmul", t, sres, sres);
  qg_op(g, "fsub", t, keep, t);
  qg_op(g, "fmul", y, y, qg_const(g, 0x3f000000u));     // 0.5
  qg_op(g, "fmul", t, t, y);
  qg_op(g, "fadd", sres, sres, t);
  // 負の数は NaN、±0 はそのまま（C と同じ）
  qg_op2(g, "mov", "", true, -1, keep, -1);              // N: 符号のビット
  qg_op2(g, "mov", ".ifn", false, sres, qg_const(g, 0x7fc00000u), -1);
  qg_op2(g, "and", "", true, -1, keep, qg_const(g, 0x7fffffffu));   // Z: ±0
  qg_op2(g, "mov", ".ifz", false, sres, keep, -1);
  qg_consume(g, t);
  qg_consume(g, y);
  qg_consume(g, keep);
  return sres;
}

// float の定数が 2 のべき乗なら、その逆数のビット（掛け算で同じ答え）。でなければ 0
static uint32_t qg_pow2_recip(Node *n) {
  FPVal fv;
  if (!qg_is_f32(n->ty) || !is_const_fp(n, &fv))
    return 0;
  uint32_t b = fv.chunk32[0], e = b >> 23 & 0xff;
  if ((b & 0x7fffff) || e < 2 || e > 252)
    return 0;
  return (b & 0x80000000u) | (254 - e) << 23;
}

static int qg_arith(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs, int cur) {
  if (qg_is_f32(ty)) {
    if (kind == ND_DIV) {
      int a = qg_expr(g, lhs, cur);
      uint32_t rc = qg_pow2_recip(rhs);
      if (rc)
        return qg_binop(g, "fmul", a, qg_const(g, rc));
      // q = a * (1/b) を、残りで 1 回直す: q += (1/b) * (a - b * q)
      int b = qg_expr(g, rhs, cur), bk = qg_temp(g);
      if (a < 0 || b < 0 || bk < 0)
        return -1;
      qg_op(g, "mov", bk, b, -1);
      qg_consume(g, b);
      int r = qg_recip(g, bk);
      int q = qg_temp(g), e = qg_temp(g);
      if (r < 0 || q < 0 || e < 0)
        return -1;
      qg_op(g, "fmul", q, a, r);
      qg_op(g, "fmul", e, bk, q);
      qg_op(g, "fsub", e, a, e);
      qg_op(g, "fmul", e, e, r);
      qg_op(g, "fadd", q, q, e);
      qg_consume(g, a);
      qg_consume(g, r);
      qg_consume(g, e);
      return q;
    }
    const char *op = kind == ND_ADD ? "fadd" : kind == ND_SUB ? "fsub" : kind == ND_MUL ? "fmul" : NULL;
    if (!op)
      return qg_fail(g, "this float operator (not yet on the GPU)"), -1;
    int a = qg_expr(g, lhs, cur);
    return qg_binop(g, op, a, qg_expr(g, rhs, cur));
  }
  if (ty->kind == TY_DOUBLE)
    return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
  if (!qg_is_i32(ty))
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  const char *op = NULL;
  switch (kind) {
  case ND_ADD: op = "add"; break;
  case ND_SUB: op = "sub"; break;
  case ND_BITAND: op = "and"; break;
  case ND_BITOR: op = "or"; break;
  case ND_BITXOR: op = "xor"; break;
  case ND_SHL: op = "shl"; break;
  case ND_SHR: op = "shr"; break;
  case ND_SAR: op = "asr"; break;
  case ND_MUL: {
    // 掛け算は 2 のべき乗の定数だけ（QPU の整数の掛け算は 24 ビット）
    int64_t c;
    Node *x = lhs;
    if (is_const_expr(rhs, &c) || (is_const_expr(lhs, &c) && (x = rhs)))
      if (qg_log2(c & 0xffffffff) >= 0)
        return qg_binop(g, "shl", qg_expr(g, x, cur), qg_const(g, (uint32_t)qg_log2(c & 0xffffffff)));
    return qg_fail(g, "integer multiplication by a non-power-of-two (the GPU multiplies only 24-bit integers)"), -1;
  }
  default:
    return qg_fail(g, kind == ND_DIV || kind == ND_REM ? "division (not yet on the GPU)"
                                                       : "this operator (not yet on the GPU)"),
           -1;
  }
  int a = qg_expr(g, lhs, cur);
  return qg_binop(g, op, a, qg_expr(g, rhs, cur));
}

// 変数・配列に v を書く（cur のマスクの要素だけ）
static int qg_assign_to(QGen *g, Node *lhs, int v, int cur) {
  if (v < 0)
    return -1;
  if (lhs->kind == ND_VAR && qg_lane(g, lhs->m.var) < 0 &&
      (qg_is_body_local(g, lhs->m.var) || qg_is_priv(g, lhs) || qg_red_index(g, lhs) >= 0)) {
    if (!(qg_is_f32(lhs->ty) || qg_is_i32(lhs->ty)))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    int k = qg_red_index(g, lhs);
    int home = k >= 0 ? qg_red_var(g, lhs, k) : qg_home(g, lhs->m.var);
    if (home < 0)
      return -1;
    if (cur == QG_ALL) {
      if (!qg_retarget(g, v, home, ""))
        qg_op(g, "mov", home, v, -1);
    } else if (!(g->flags_mask == cur && qg_retarget(g, v, home, ".ifnz"))) {
      qg_flags_of(g, cur);
      qg_op2(g, "mov", ".ifnz", false, home, v, -1);
    }
    return home;
  }
  if (lhs->kind == ND_DEREF) {
    int j = qg_index(g, lhs->m.lhs, lhs->ty);
    if (j < 0)
      return -1;
    qg_store(g, j, v, cur);
    return v;
  }
  if (lhs->kind == ND_VAR)
    return qg_fail(g, "the loop writes a variable from outside the loop (use reduction or private)"), -1;
  return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
}

// 式に書き込み・呼び出しがあるか（?: と && || の右は、両方を計算するので）
static bool qg_has_effect(Node *n) {
  if (!n)
    return false;
  switch (n->kind) {
  case ND_ASSIGN:
  case ND_ARITH_ASSIGN:
  case ND_POST_INCDEC:
  case ND_FUNCALL:
  case ND_STMT_EXPR:
    return true;
  case ND_VAR:
  case ND_NUM:
    return false;
  case ND_COND:
    return qg_has_effect(n->ctrl.cond) || qg_has_effect(n->ctrl.then) || qg_has_effect(n->ctrl.els);
  default:
    return qg_has_effect(n->m.lhs) || qg_has_effect(n->m.rhs);
  }
}

static bool qg_is_cmp(Node *e) {
  return e->kind == ND_EQ || e->kind == ND_NE || e->kind == ND_LT || e->kind == ND_LE || e->kind == ND_GT ||
         e->kind == ND_GE || e->kind == ND_NOT || e->kind == ND_LOGAND || e->kind == ND_LOGOR;
}

// 条件の式のフラグを立てる。「真」を表す条件を返す（失敗は -1）
static int qg_flags(QGen *g, Node *n, int cur);

// 0・1 の int にする
static int qg_bool(QGen *g, Node *n, int cur) {
  if (n->kind == ND_LOGAND || n->kind == ND_LOGOR) {
    if (qg_has_effect(n->m.rhs))
      return qg_fail(g, "&& and || with side effects on the right (not on the GPU)"), -1;
    int a = qg_bool(g, n->m.lhs, cur);
    return qg_binop(g, n->kind == ND_LOGAND ? "and" : "or", a, qg_bool(g, n->m.rhs, cur));
  }
  int zero = qg_const(g, 0), one = qg_const(g, 1);
  int d = qg_temp(g);
  if (d < 0 || zero < 0 || one < 0)
    return -1;
  qg_op(g, "mov", d, zero, -1);
  int p = qg_flags(g, n, cur);
  if (p < 0)
    return -1;
  qg_op2(g, "mov", qg_sfx[p], false, d, one, -1);
  return d;
}

static int qg_flags(QGen *g, Node *n, int cur) {
  if (g->why)
    return -1;
  add_type(n);
  switch (n->kind) {
  case ND_NOT: {
    int p = qg_flags(g, n->m.lhs, cur);
    return p < 0 ? -1 : (int)qg_pnot((QPred)p);
  }
  case ND_LOGAND:
  case ND_LOGOR: {
    int b = qg_bool(g, n, cur);
    if (b < 0)
      return -1;
    qg_op2(g, "mov", "", true, -1, b, -1);
    return P_NZ;
  }
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: {
    Node *l = n->m.lhs, *r = n->m.rhs;
    add_type(l);
    add_type(r);
    Type *t = l->ty;
    bool eq = n->kind == ND_EQ || n->kind == ND_NE;
    // a > b は b < a、a <= b は !(b < a)、a >= b は !(a < b)
    bool swap = n->kind == ND_GT || n->kind == ND_LE;
    bool negate = n->kind == ND_GE || n->kind == ND_LE || n->kind == ND_NE;
    if (qg_is_f32(t) && qg_is_f32(r->ty)) {
      int a = qg_expr(g, swap ? r : l, cur);
      int b = qg_expr(g, swap ? l : r, cur);
      if (a < 0 || b < 0)
        return -1;
      qg_op2(g, "fsub", "", true, -1, a, b);
      QPred p = eq ? P_Z : P_N;        // a - b == 0、a - b < 0
      return negate ? qg_pnot(p) : p;
    }
    if (qg_is_i32(t) && qg_is_i32(r->ty)) {
      int a = qg_expr(g, swap ? r : l, cur);
      int b = qg_expr(g, swap ? l : r, cur);
      if (a < 0 || b < 0)
        return -1;
      if (eq) {
        qg_op2(g, "sub", "", true, -1, a, b);
        return n->kind == ND_EQ ? P_Z : P_NZ;
      }
      if (t->is_unsigned) {    // 符号のビットを反転して、符号つきで比べる
        int sb = qg_const(g, 0x80000000u);
        a = qg_binop(g, "xor", a, sb);
        b = qg_binop(g, "xor", b, sb);
        if (a < 0 || b < 0)
          return -1;
      }
      // a < b は max(a, b) != a（引き算はあふれうるので使わない）
      int m = qg_temp(g);    // a はもう一度読むので、まだ返さない
      if (m < 0)
        return -1;
      qg_op(g, "max", m, a, b);
      qg_op2(g, "sub", "", true, -1, m, a);
      return negate ? P_Z : P_NZ;
    }
    return qg_fail(g, "comparisons of these types (the GPU compares float, int and unsigned)"), -1;
  }
  default: {
    Node *e = n;
    if (e->kind == ND_CAST && e->ty->kind == TY_BOOL)
      e = e->m.lhs;
    if (e != n && qg_is_cmp(e))
      return qg_flags(g, e, cur);
    int v = qg_expr(g, e, cur);
    if (v < 0)
      return -1;
    if (qg_is_f32(e->ty)) {    // -0.0 も偽
      int t = qg_binop(g, "and", v, qg_const(g, 0x7fffffffu));
      if (t < 0)
        return -1;
      v = t;
    } else if (!qg_is_i32(e->ty)) {
      return qg_fail(g, "conditions of this type (not on the GPU)"), -1;
    }
    qg_op2(g, "mov", "", true, -1, v, -1);
    return P_NZ;
  }
  }
}

// mask の要素のうち、条件が偽のものを 0 にする（&& は順に）
static bool qg_clear_false(QGen *g, int mask, Node *cond, int cur) {
  add_type(cond);
  Node *e = cond;
  if (e->kind == ND_CAST && e->ty->kind == TY_BOOL)
    e = e->m.lhs;
  if (e->kind == ND_LOGAND && !qg_has_effect(e->m.rhs))
    return qg_clear_false(g, mask, e->m.lhs, cur) && qg_clear_false(g, mask, e->m.rhs, cur);
  int zero = qg_const(g, 0);
  int p = qg_flags(g, cond, cur);
  if (p < 0 || zero < 0)
    return false;
  qg_op2(g, "mov", qg_sfx[qg_pnot((QPred)p)], false, mask, zero, -1);
  return !g->why;
}

// sqrtf・fabsf・fminf・fmaxf（この翻訳単位で定義していないもの）
static int qg_call(QGen *g, Node *n, int cur) {
  Node *f = n->call.expr;
  if (f->kind != ND_VAR || f->m.var->ty->kind != TY_FUNC || f->m.var->is_definition || !f->m.var->name)
    return qg_fail(g, "a function call (not on the GPU; sqrtf, fabsf, fminf and fmaxf are)"), -1;
  const char *name = f->m.var->name;
  Obj *a1 = n->call.args, *a2 = a1 ? a1->param_next : NULL;
  int nargs = !a1 ? 0 : !a2 ? 1 : a2->param_next ? 3 : 2;
  bool one = !strcmp(name, "sqrtf") || !strcmp(name, "fabsf");
  bool two = !strcmp(name, "fminf") || !strcmp(name, "fmaxf");
  if (!qg_is_f32(n->ty) || !((one && nargs == 1) || (two && nargs == 2)))
    return qg_fail(g, "a function call (not on the GPU; sqrtf, fabsf, fminf and fmaxf are)"), -1;
  add_type(a1->arg_expr);
  if (two)
    add_type(a2->arg_expr);
  if (!qg_is_f32(a1->arg_expr->ty) || (two && !qg_is_f32(a2->arg_expr->ty)))
    return qg_fail(g, "a function call with these argument types (not on the GPU)"), -1;
  int x = qg_expr(g, a1->arg_expr, cur);
  if (!strcmp(name, "sqrtf"))
    return qg_sqrt(g, x);
  if (!strcmp(name, "fabsf"))
    return qg_binop(g, "and", x, qg_const(g, 0x7fffffffu));
  return qg_binop(g, name[1] == 'm' && name[2] == 'i' ? "fmin" : "fmax", x, qg_expr(g, a2->arg_expr, cur));
}

static int qg_expr(QGen *g, Node *n, int cur) {
  if (g->why)
    return -1;
  add_type(n);    // 文の式の型は、まだ付いていないことがある（コード生成の前に付ける）
  FPVal fv;
  int64_t iv;
  if (qg_is_f32(n->ty) && is_const_fp(n, &fv))
    return qg_const(g, fv.chunk32[0]);
  if (qg_is_i32(n->ty) && is_const_expr(n, &iv))
    return qg_const(g, (uint32_t)iv);
  switch (n->kind) {
  case ND_VAR:
    return qg_var(g, n);
  case ND_DEREF: {
    const char *why = g->why;
    int j = qg_index(g, n->m.lhs, n->ty);
    if (j < 0 && !why && g->why && !strcmp(g->why, QG_INDEX_MSG)) {
      g->why = NULL;    // 続いた番地でなければ、TMU で読む
      return qg_gather(g, n->m.lhs, n->ty, cur);
    }
    return j < 0 ? -1 : qg_load(g, j);
  }
  case ND_CAST: {
    add_type(n->m.lhs);
    Type *to = n->ty, *from = n->m.lhs->ty;
    if (to->kind == TY_BOOL || (qg_is_i32(to) && from->kind == TY_BOOL)) {
      Node *e = n->m.lhs;
      if (from->kind == TY_BOOL && e->kind == ND_CAST)    // (int)(_Bool)x
        e = e->m.lhs;
      if (qg_is_cmp(e))
        return qg_bool(g, e, cur);
      return qg_bool(g, n->ty->kind == TY_BOOL ? n : e, cur);
    }
    if (qg_is_i32(to) && qg_is_i32(from))
      return qg_expr(g, n->m.lhs, cur);
    if (qg_is_f32(to) && qg_is_f32(from))
      return qg_expr(g, n->m.lhs, cur);
    if (qg_is_f32(to) && qg_is_i32(from)) {
      if (from->is_unsigned)
        return qg_fail(g, "unsigned to float (the GPU converts only signed int)"), -1;
      return qg_unop(g, "itof", qg_expr(g, n->m.lhs, cur));
    }
    if (qg_is_i32(to) && qg_is_f32(from)) {
      if (to->is_unsigned)
        return qg_fail(g, "float to unsigned (the GPU converts only to signed int)"), -1;
      return qg_unop(g, "ftoi", qg_expr(g, n->m.lhs, cur));
    }
    if (qg_is_f32(to) && from->kind == TY_DOUBLE) {
      Node *e = n->m.lhs;
      if (e->kind == ND_ADD || e->kind == ND_SUB || e->kind == ND_MUL) {
        const char *op = e->kind == ND_ADD ? "fadd" : e->kind == ND_SUB ? "fsub" : "fmul";
        int a = qg_f64_as_f32(g, e->m.lhs, cur);
        return qg_binop(g, op, a, qg_f64_as_f32(g, e->m.rhs, cur));
      }
      return qg_f64_as_f32(g, e, cur);
    }
    if (to->kind == TY_DOUBLE || from->kind == TY_DOUBLE)
      return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
    return qg_fail(g, "the GPU computes only float, int and unsigned (32-bit)"), -1;
  }
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_REM:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    return qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
  case ND_POS:
    return qg_expr(g, n->m.lhs, cur);
  case ND_NEG:
    if (qg_is_f32(n->ty))   // 符号のビットを反転（-0.0 も C と同じ）
      return qg_binop(g, "xor", qg_expr(g, n->m.lhs, cur), qg_const(g, 0x80000000u));
    if (qg_is_i32(n->ty))
      return qg_binop(g, "sub", qg_const(g, 0), qg_expr(g, n->m.lhs, cur));
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  case ND_BITNOT:
    if (!qg_is_i32(n->ty))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    return qg_unop(g, "not", qg_expr(g, n->m.lhs, cur));
  case ND_ASSIGN:
    return qg_assign_to(g, n->m.lhs, qg_expr(g, n->m.rhs, cur), cur);
  case ND_ARITH_ASSIGN: {
    Node *lhs = n->m.lhs;
    add_type(lhs);
    add_type(n->m.rhs);
    if (!((qg_is_f32(lhs->ty) && qg_is_f32(n->m.rhs->ty)) || (qg_is_i32(lhs->ty) && qg_is_i32(n->m.rhs->ty))))
      return qg_fail(g, "a compound assignment that mixes types (not yet on the GPU)"), -1;
    if (!(lhs->kind == ND_VAR || lhs->kind == ND_DEREF))
      return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
    return qg_assign_to(g, lhs, qg_arith(g, n->arith_kind, lhs->ty, lhs, n->m.rhs, cur), cur);
  }
  case ND_POST_INCDEC: {
    Node *lhs = n->m.lhs;
    add_type(lhs);
    add_type(n->m.rhs);
    if (!(qg_is_f32(lhs->ty) || qg_is_i32(lhs->ty)) || !(lhs->kind == ND_VAR || lhs->kind == ND_DEREF))
      return qg_fail(g, "this ++ or -- (not on the GPU)"), -1;
    int old = qg_expr(g, lhs, cur);
    int keep = qg_temp(g);
    if (old < 0 || keep < 0)
      return -1;
    qg_op(g, "mov", keep, old, -1);     // 前の値（置き場所は書き換わる）
    qg_assign_to(g, lhs, qg_arith(g, ND_ADD, lhs->ty, lhs, n->m.rhs, cur), cur);
    return keep;
  }
  case ND_COMMA:
  case ND_CHAIN:
    qg_expr(g, n->m.lhs, cur);
    return qg_expr(g, n->m.rhs, cur);
  case ND_COND: {
    if (qg_has_effect(n->ctrl.then) || qg_has_effect(n->ctrl.els))
      return qg_fail(g, "?: with side effects (not on the GPU)"), -1;
    if (!(qg_is_f32(n->ty) || qg_is_i32(n->ty)))
      return qg_fail(g, "?: of this type (not on the GPU)"), -1;
    int a = qg_expr(g, n->ctrl.then, cur);
    int b = qg_expr(g, n->ctrl.els, cur);
    int d = qg_temp(g);
    if (a < 0 || b < 0 || d < 0)
      return -1;
    qg_op(g, "mov", d, b, -1);
    int p = qg_flags(g, n->ctrl.cond, cur);
    if (p < 0)
      return -1;
    qg_op2(g, "mov", qg_sfx[p], false, d, a, -1);
    return d;
  }
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
  case ND_NOT:
  case ND_LOGAND:
  case ND_LOGOR:
    return qg_bool(g, n, cur);
  case ND_FUNCALL:
    return qg_call(g, n, cur);
  default:
    return qg_fail(g, "this expression (not yet on the GPU)"), -1;
  }
}

// 文に break・continue があるか（入れ子のループの中のものは除く）
static bool qg_has_jump(Node *n);

static bool qg_has_jump1(Node *n) {
  switch (n->kind) {
  case ND_BREAK:
  case ND_CONT:
    return true;
  case ND_BLOCK:
    return qg_has_jump(n->blk.body);
  case ND_IF:
    return qg_has_jump(n->ctrl.then) || qg_has_jump(n->ctrl.els);
  default:
    return false;
  }
}

static bool qg_has_jump(Node *n) {
  for (; n; n = n->next)
    if (qg_has_jump1(n))
      return true;
  return false;
}

static bool qg_stmts(QGen *g, Node *n, int cur);

// 値を使わない式（文・for の 3 つ目）。x++ は slimcc では (x += 1) - 1 の形なので、引く分は計算しない
static void qg_effect(QGen *g, Node *e, int cur) {
  add_type(e);
  if (e->kind == ND_CAST)
    e = e->m.lhs;
  if (e->kind == ND_ADD && e->m.lhs->kind == ND_ARITH_ASSIGN && e->m.rhs->kind == ND_NUM)
    e = e->m.lhs;
  qg_expr(g, e, cur);
}

static void qg_newlabel(QGen *g, char *buf, size_t n, const char *what) {
  snprintf(buf, n, "%s%d", what, ++g->nlabel);
}

static void qg_branch(QGen *g, const char *cond, const char *label) {
  char line[64];
  snprintf(line, sizeof line, "brr%s -, %s", cond, label);
  qg_raw(g, line);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
}

// どの要素も動いていなければ飛ばす
static void qg_skip_if_none(QGen *g, int mask, const char *label) {
  qg_flags_of(g, mask);
  qg_branch(g, ".allz", label);
}

static bool qg_if(QGen *g, Node *n, int cur) {
  int ones = cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur;
  int then_m = qg_alloc(g, -1);
  if (then_m < 0 || ones < 0)
    return false;
  int mark = g->ntemps;
  qg_op(g, "mov", then_m, ones, -1);
  qg_clear_false(g, then_m, n->ctrl.cond, cur);
  int else_m = -1;
  if (n->ctrl.els) {
    else_m = qg_alloc(g, -1);
    if (else_m < 0)
      return false;
    int t = qg_unop(g, "not", then_m);
    qg_op(g, "and", else_m, ones, t);
  }
  qg_release(g, mark);
  char skip[24];
  qg_newlabel(g, skip, sizeof skip, "then_end");
  qg_skip_if_none(g, then_m, skip);
  qg_stmts(g, n->ctrl.then, then_m);
  qg_label(g, skip);
  qg_forget_arrays(g);
  if (else_m >= 0) {
    qg_newlabel(g, skip, sizeof skip, "else_end");
    qg_skip_if_none(g, else_m, skip);
    qg_stmts(g, n->ctrl.els, else_m);
    qg_label(g, skip);
    qg_forget_arrays(g);
  }
  qg_free(g, then_m);
  qg_free(g, else_m);
  return !g->why;
}

// for・while（ND_FOR）と do（ND_DO）
static bool qg_loop(QGen *g, Node *n, int cur) {
  if (g->nloops == QG_MAX_LOOP)
    return qg_fail(g, "loops nested too deeply");
  g->has_loop = true;
  bool is_do = n->kind == ND_DO;
  if (!is_do && n->ctrl.for_init)
    qg_stmts(g, n->ctrl.for_init, cur);
  int start = cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur;
  int loopm = qg_alloc(g, -1);
  if (loopm < 0 || start < 0)
    return false;
  bool jumps = qg_has_jump(n->ctrl.then);
  int iterm = jumps ? qg_alloc(g, -1) : loopm;
  if (iterm < 0)
    return false;
  qg_op(g, "mov", loopm, start, -1);
  qg_forget_arrays(g);
  // for・while は条件を前で 1 回調べ、後ろでも調べて戻る（戻りの分岐を 1 つにする）
  char head[24], exit[24];
  qg_newlabel(g, head, sizeof head, "loop_body");
  qg_newlabel(g, exit, sizeof exit, "loop_exit");
  int mark = g->ntemps;
  if (!is_do && n->ctrl.cond) {
    qg_clear_false(g, loopm, n->ctrl.cond, loopm);
    qg_release(g, mark);
    qg_skip_if_none(g, loopm, exit);
  }
  qg_flags_of(g, loopm);
  qg_label(g, head);
  g->flags_mask = loopm;    // 入ってくる道（前の調べ・後ろからの分岐）は、どちらもフラグがこのマスク
  if (jumps)
    qg_op(g, "mov", iterm, loopm, -1);
  g->loops[g->nloops++] = (QLoop){loopm, iterm};
  qg_stmts(g, n->ctrl.then, iterm);
  g->nloops--;
  qg_forget_arrays(g);
  if (!is_do && n->ctrl.for_inc) {
    mark = g->ntemps;
    qg_effect(g, n->ctrl.for_inc, loopm);
    qg_release(g, mark);
  }
  if (n->ctrl.cond) {
    mark = g->ntemps;
    qg_clear_false(g, loopm, n->ctrl.cond, loopm);
    qg_release(g, mark);
  }
  qg_flags_of(g, loopm);
  qg_branch(g, ".anynz", head);
  qg_label(g, exit);
  qg_forget_arrays(g);
  if (iterm != loopm)
    qg_free(g, iterm);
  qg_free(g, loopm);
  return !g->why;
}

static bool qg_stmts(QGen *g, Node *n, int cur) {
  for (; n && !g->why; n = n->next) {
    int mark = g->ntemps;
    switch (n->kind) {
    case ND_BLOCK:
      qg_stmts(g, n->blk.body, cur);
      break;
    case ND_EXPR_STMT:
      qg_effect(g, n->m.lhs, cur);
      break;
    case ND_NULL_STMT:
    case ND_NULL_EXPR:
      break;
    case ND_IF:
      qg_if(g, n, cur);
      break;
    case ND_FOR:
    case ND_DO:
      qg_loop(g, n, cur);
      break;
    case ND_BREAK:
    case ND_CONT: {
      if (!g->nloops)
        return qg_fail(g, "break or continue outside a loop");
      QLoop *l = &g->loops[g->nloops - 1];
      int t = qg_unop(g, "not", cur == QG_ALL ? qg_const(g, 0xffffffffu) : cur);
      if (t < 0)
        break;
      if (n->kind == ND_BREAK)
        qg_op(g, "and", l->loop, l->loop, t);
      if (l->iter != l->loop)
        qg_op(g, "and", l->iter, l->iter, t);
      break;
    }
    default:
      qg_fail(g, "this statement (not on the GPU)");
    }
    qg_release(g, mark);
    // break・continue で抜けた要素は、この後の文を動かさない
    if (g->nloops && cur != QG_ALL && qg_has_jump1(n)) {
      QLoop *l = &g->loops[g->nloops - 1];
      if (cur != l->iter)
        qg_op(g, "and", cur, cur, l->iter);
    }
  }
  return !g->why;
}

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

// 結果
typedef struct {
  const char *why;           // 直せないときの理由（このときほかは空）
  char *words;               // 機械語の C の文字列（"0x…, 0x…"）
  int ncode;
  int narr, nsc, nred;
  unsigned shape;            // 書く配列（ビット 0〜7）| 塊ごとの演算の数 << 8（10 ビット）| DMA の読み書きの数 << 18
  unsigned red;              // reduction: 変数ごとに 4 ビット（演算 3 ビット | float << 3）
  char *args;                // 引数の C の文字列（配列の番地…、外の変数の番地…、reduction の変数の番地…）
} QpuLoop;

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
  return cnt;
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
  for (int j = 0; j < g->narr; j++) {
    g->arr_reg[j] = qg_alloc(g, 0);
    g->arr_val[j] = -1;
    g->arr_written[j] = false;
  }
  for (int k = 0; k < g->nsc; k++)
    g->sc_reg[k] = qg_alloc(g, 1);
  for (int k = 0; k < g->ncst; k++)
    g->cst_reg[k] = qg_alloc(g, 1);
  for (int k = 0; k < g->ngat; k++)
    g->gat_reg[k] = qg_alloc(g, 1);
  for (int r = 0; r < g->nred; r++) {
    g->red_home[r] = qg_alloc(g, -1);
    g->red_addr[r] = qg_alloc(g, 0);
    g->loc[g->nloc] = g->red_obj[r];
    g->loc_reg[g->nloc++] = g->red_home[r];
  }
  return cnt;
}

static void qg_unif(QGen *g, int r) {
  char line[64];
  snprintf(line, sizeof line, "mov %s, unif", r < 0 ? "-" : qg_name(r));
  qg_line(g, line, r, NULL, 0);
}

// ループの本体（字句 body〜end）を QPU の機械語に。vtok は繰り返しの変数（int）。collapse(2) なら内側の
// 変数 xtok と内側の数の式 wtext も
static QpuLoop qg_compile(Token *body, Token *end, Token *vtok, Token *xtok, const char *wtext, OmpClauses *c) {
  QpuLoop res = {0};
  res.why = qg_prescan(body, end);
  if (res.why)
    return res;

  // 本体を、使わない木として読む（今のスコープの子にしない。繰り返しの変数を int で宣言しておく）。
  // ob_range は字句をつなぎ替えるので、写しを読む（元の字句は後で CPU のループに使う）
  Token head = {0}, *tc = &head;
  for (Token *t = body; t != end; t = t->next) {
    Token *cp = calloc(1, sizeof(Token));
    *cp = *t;
    tc = tc->next = cp;
  }
  tc->next = omp_tokenize("");
  Scope *saved = scope;
  enter_isolated_scope();
  QGen *g = calloc(1, sizeof(QGen));
  g->dims = xtok ? 2 : 1;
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
  g->last_w = -1;
  g->flags_mask = -1;
  g->red = &c->red;
  g->priv = &c->priv;
  g->cl = c;
  leave_scope();
  scope = saved;

  int cnt = qg_fixed_regs(g, xtok != NULL);
  int one = xtok ? qg_const(g, 1) : -1;
  for (int k = 0; k < c->red.n; k++)
    if (!g->why && (!strcmp(c->red.op[k], "&&") || !strcmp(c->red.op[k], "||")))
      qg_fail(g, "this reduction (not on the GPU)");

  int body_ops = 0, body_last_w = -1;
  if (!g->why)
    qg_stmts(g, node, QG_ALL);
  if (!g->why) {
    int narr = g->narr, nsc = g->nsc, ncst = g->ncst, nred = g->nred, ngat = g->ngat;
    cnt = qg_second_pass(g, xtok != NULL);
    one = xtok ? qg_const(g, 1) : -1;
    qg_stmts(g, node, QG_ALL);
    if (!g->why && (narr != g->narr || nsc != g->nsc || ncst != g->ncst || nred != g->nred || ngat != g->ngat))
      qg_fail(g, "internal error in the GPU code: the second pass differs");
    body_ops = g->nops;
    body_last_w = g->last_w;
  }
  bool wrote = g->nred > 0;
  for (int j = 0; j < g->narr; j++)
    wrote |= g->arr_written[j];
  if (!g->why && !wrote)
    qg_fail(g, "the loop writes no array");
  if (g->why) {
    res.why = g->why;
    free(g->text.p);
    for (int j = 0; j < g->narr; j++)
      free(g->arr_key[j]);
    free(g);
    return res;
  }

  // 前置き: ユニフォームは 塊の数、歩幅（バイト）、最初の I（collapse(2) なら最初の X）、I（X）の歩幅、
  // W（1 次元は 0）、最初の Y（1 次元は 0）、配列の番地…、外の変数…、reduction の書き出し先…
  OmpStr body_text = g->text;
  g->text = (OmpStr){0};
  g->last_w = -1;
  char line[96];
  int ln = g->lane_reg[xtok ? 1 : 0];
  qg_unif(g, cnt);
  qg_unif(g, g->stride_reg);
  qg_raw(g, "mov r0, unif");
  qg_raw(g, "mov r1, elem_num");
  snprintf(line, sizeof line, "add %s, r0, r1", qg_name(ln));
  qg_line(g, line, ln, NULL, 0);
  qg_unif(g, g->astep_reg);
  qg_unif(g, g->w_reg);
  qg_unif(g, xtok ? g->lane_reg[0] : -1);
  for (int j = 0; j < g->narr; j++)
    qg_unif(g, g->arr_reg[j]);
  for (int k = 0; k < g->nsc; k++)
    qg_unif(g, g->sc_reg[k]);
  for (int r = 0; r < g->nred; r++)
    qg_unif(g, g->red_addr[r]);
  for (int k = 0; k < g->ngat; k++)
    qg_unif(g, g->gat_reg[k]);
  for (int k = 0; k < g->ncst; k++) {
    snprintf(line, sizeof line, "ldi %s, 0x%x", qg_name(g->cst_reg[k]), g->cst[k]);
    qg_line(g, line, g->cst_reg[k], NULL, 0);
  }
  for (int r = 0; r < g->nred; r++) {
    snprintf(line, sizeof line, "ldi %s, 0x%x", qg_name(g->red_home[r]),
             qg_red_identity(g->red_op[r], g->red_float[r]));
    qg_line(g, line, g->red_home[r], NULL, 0);
  }
  // VPM と DMA の設定（docs/qpu.md、samples/qpu_vec.c と同じ。行は qpu_num）
  qg_raw(g, "mov r1, qpu_num");
  qg_raw(g, "ldi r2, 0x81011000");
  qg_raw(g, "shl r3, r1, 4");
  snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->setup_dmald));
  qg_line(g, line, g->setup_dmald, NULL, 0);
  qg_raw(g, "ldi r2, 0x101a00");
  snprintf(line, sizeof line, "or %s, r2, r1", qg_name(g->setup_vpmrd));
  qg_line(g, line, g->setup_vpmrd, NULL, 0);
  qg_raw(g, "ldi r2, 0x1a00");
  snprintf(line, sizeof line, "or %s, r2, r1", qg_name(g->setup_vpmwr));
  qg_line(g, line, g->setup_vpmwr, NULL, 0);
  qg_raw(g, "ldi r2, 0x80904000");
  qg_raw(g, "shl r3, r1, 7");
  snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->setup_dmast));
  qg_line(g, line, g->setup_dmast, NULL, 0);
  if (xtok)
    qg_normalize(g, 0, one);
  qg_raw(g, "nop");
  qg_label(g, "loop");
  OmpStr pro = g->text;
  g->text = (OmpStr){0};
  g->last_w = body_last_w;

  // 次の塊へ（配列の番地は A、歩幅は B）
  for (int j = 0; j < g->narr; j++)
    qg_op(g, "add", g->arr_reg[j], g->arr_reg[j], g->stride_reg);
  qg_op(g, "add", ln, ln, g->astep_reg);
  if (xtok)
    qg_normalize(g, 1, one);
  snprintf(line, sizeof line, "sub.setf %s, %s, 1", qg_name(cnt), qg_name(cnt));
  qg_line(g, line, cnt, &cnt, 1);
  qg_branch(g, ".anynz", "loop");
  // reduction: 16 の要素の途中の値を書き出す（ランタイムがまとめる）
  for (int r = 0; r < g->nred; r++) {
    int s;
    snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
    qg_line(g, line, -1, &s, 1);
    snprintf(line, sizeof line, "mov vpm, %s", qg_name(s = g->red_home[r]));
    qg_line(g, line, -1, &s, 1);
    snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
    qg_line(g, line, -1, &s, 1);
    snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(s = g->red_addr[r]));
    qg_line(g, line, -1, &s, 1);
    qg_raw(g, "mov -, vw_wait");
  }
  qg_raw(g, "nop ; thrend");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  OmpStr s = pro;
  omp_add(&s, body_text.p ? body_text.p : "");
  omp_add(&s, g->text.p ? g->text.p : "");
  free(body_text.p);
  free(g->text.p);

  if (getenv("SLIMCC_QPU_DUMP"))
    fprintf(stderr, "---- QPU (%s:%d)\n%s----\n", vtok->file->name, vtok->line_no, s.p);
  uint32_t *words;
  char err[160];
  int n = qpu_asm(s.p, &words, err, sizeof err);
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
    res.narr = g->narr;
    res.nsc = g->nsc;
    res.nred = g->nred;
    OmpStr a = {0};
    int na = 0;
    for (int j = 0; j < g->narr; j++) {
      omp_addf(&a, "%s%s", na++ ? ", " : "", g->arr_key[j]);
      if (g->arr_written[j])
        res.shape |= 1u << j;
    }
    for (int k = 0; k < g->nsc; k++)
      omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->sc_tok[k]->len, g->sc_tok[k]->loc);
    for (int r = 0; r < g->nred; r++) {
      res.red |= (unsigned)(g->red_op[r] | g->red_float[r] << 3) << (4 * r);
      omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->red_tok[r]->len, g->red_tok[r]->loc);
    }
    for (int k = 0; k < g->ngat; k++)
      omp_addf(&a, "%s%s", na++ ? ", " : "", g->gat_args[k]);
    res.args = a.p ? a.p : calloc(1, 8);
    if (!a.p)
      strcpy(res.args, "0");
    int ops = g->has_loop ? 1023 : (body_ops < 1023 ? body_ops : 1023);
    res.shape |= (unsigned)ops << 8 | (unsigned)(g->nmem < 255 ? g->nmem : 255) << 18 | (unsigned)g->ngat << 26;
  }
  free(s.p);
  for (int j = 0; j < g->narr; j++)
    free(g->arr_key[j]);
  for (int k = 0; k < g->ngat; k++)
    free(g->gat_args[k]);
  free(g);
  return res;
}
