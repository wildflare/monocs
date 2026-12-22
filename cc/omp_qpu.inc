// ---- #pragma omp target のループを GPU（VideoCore IV の QPU）の機械語にする（2026-12-04。段階 2〜5 と続き）----
// omp.inc から取り込む。ループの本体を木に読み、次の形だけなら QPU のアセンブリを作り、コンパイルの時点で
// 機械語にする（cc/qpu_asm.c = lib/qpu/qpu_asm.c）。どこで動かすか（GPU か CPU か）は実行のときに
// ランタイム（os/libc/omp_target.c の __monocs_omp_target）が決める。直せないループは CPU で動く（理由は
// MONOCS_OMP_REPORT=1 で出る）。
//   for (int I = LB; I < UB; I++)（<= も。++I・I += 1 も）。collapse(2) なら、その本体が
//   for (int X = 0; X < W; X++) BODY だけで（W は定数か外の変数）、16 の要素に X を並べる（行をまたぐ）
//   本体: 宣言・代入・複合代入・++・--・if・else・for・while・do・break・continue
//   読み書き: 外の配列・ポインタ P の P[添字]（要素は 4 バイトの float・int・unsigned）。添字は I（collapse(2)
//     なら Y * W + X）に定数か外の int の変数を足し引きしたもの（16 の要素で続いた番地になる形）。ほかの添字
//     （P[k[i]] など）は、読むのは TMU（qg_gather）、書くのは要素ごとの 1 語の DMA（qg_scatter）。外の変数は
//     読むだけ（reduction・private を除く）。本体の中で宣言した変数、I・X・Y そのもの（int）
//   計算: float の + - * / と単項の -、sqrtf・fabsf・fminf・fmaxf、int・unsigned の + - * / % & | ^ ~ << >>、
//     int → float、float → int、比較、! && ||、?:。double は「float を double にして + - * し、すぐ float に
//     戻す」形だけ（double で計算して float に丸めたものは float の計算と同じ。Figueroa の二重丸めの結果）
//   reduction（+ * min max & | ^。* は float だけ、& | ^ は int だけ）と private の変数
// 1 つの QPU は 16 回分の繰り返しを 16 の要素で計算する。q 番目の QPU は 16 回分の塊 q、q + nqpu、… を受け持つ。
// 読むだけの配列は TMU で読み、次の塊の分を先に頼んでおく。書くだけの配列は VPM の行に 2〜4 塊ためて 1 回の DMA で
// 書き出す。読みも書きもする配列は、塊ごとに DMA で VPM の行（QPU ごとに別）に読み、VPM から DMA で書き出す。
// 要素ごとに道が分かれるところ（if・ループ）は「動いている要素」のマスク（-1・0）を持ち、変数・配列への書き込みを
// マスクで条件付きにする（.ifnz）。ループは、まだ回っている要素がなくなるまで回る。
// 同じ計算（変数と定数の + - *）は、本体の木に 2 回以上出れば決まったレジスタに置いて使い回す（CSE）。

int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen);   // cc/qpu_asm.c

#define QG_MAX_ARR 8
#define QG_MAX_SC 16
#define QG_MAX_CST 24
#define QG_MAX_LOC 64
#define QG_MAX_RED 4
#define QG_MAX_TEMP 256
#define QG_MAX_LOOP 16
#define QG_MAX_GAT 4
#define QG_MAX_SCT 3        // ばらばらの番地へ書く配列
#define QG_MAX_CSEK 64      // 本体の木で数える純粋な計算の種類
#define QG_MAX_CSE 10       // そのうち決まったレジスタに置くもの
#define QG_MAX_DEP 6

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
  bool lane_small;          // I・X・Y を 2^24 より小さいとみなして float にした（ランタイムが範囲を確かめる）
  int temp_rr;              // 次に探す一時のアキュムレーター（0..2 = r1..r3）
  int flags_mask;           // フラグが今「このマスクの 0 の要素で Z」を表しているレジスタ（-1: わからない）
  int nlabel;
  int narr;
  char *arr_key[QG_MAX_ARR];   // C の式（"(void *)((P) + (ofs))"）。同じものは同じ流れ
  int arr_reg[QG_MAX_ARR];
  int arr_val[QG_MAX_ARR];     // この塊で読んだ・書いた値（なければ -1）
  bool arr_written[QG_MAX_ARR];
  // 読むだけの配列（1 回目で書かなかったもの。2 回目から）: TMU で次の塊の分を先に頼んでおき、塊の始めに受け取る
  bool pass2;
  bool arr_ro[QG_MAX_ARR];
  int arr_pin[QG_MAX_ARR];     // 塊の始めに受け取った値
  int laneoff_reg, nextoff_reg;  // 要素の番号 × 4、それに歩幅を足したもの（次の塊の番地）
  bool stored;                 // この塊でもう書き出した（DMA で読む前に、書き出しの終わりを待つ）
  // 書くだけの配列（読まず、いつも全部の要素に書くもの）: batch 個の塊を VPM の行にためて、1 回の DMA で書き出す
  bool arr_loaded[QG_MAX_ARR];   // 1 回目で読んだ（条件付きの書き込みの、今の値の読み込みも）
  bool arr_batch[QG_MAX_ARR];
  int batch;                     // 1 回の DMA の塊の数（0: ためない）
  int bvpm_reg[QG_MAX_ARR], bdma_reg[QG_MAX_ARR];  // VPM に書く設定（行の始め）、DMA の設定（行の数は 0）
  int sub_reg;                   // ためた塊の数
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
  // ばらばらの番地への書き込み（P[k[i]] = v）: 要素ごとに 1 語の DMA（番地を回して要素 0 に）
  int nsct;
  Obj *sct_obj[QG_MAX_SCT];
  int sct_reg[QG_MAX_SCT];
  char *sct_args[QG_MAX_SCT];
  int dummy_reg, sct_setup_reg;   // 動いていない要素の書き先（捨てる場所）、1 語の DMA の設定
  int sct_su_reg, sct_rot_reg;    // 要素ごとの DMA の設定（A）、回した番地
  OmpClauses *cl;
  QLoop loops[QG_MAX_LOOP];
  int nloops;
  bool has_loop;
  Scope *body_scope;        // 本体の中で宣言した変数を見分ける
  int setup_dmald, setup_vpmrd, setup_vpmwr, setup_dmast, stride_reg, astep_reg, w_reg;
  // 同じ計算を 2 回しない（CSE）: 本体の木に 2 回以上出る、変数と定数だけの + - * を決まったレジスタに置き、
  // 入力の変数を書き換えるまで使い回す。道が合わさるところでは両方の道で有効なものだけ残し、ループの戻りでは
  // 頭で有効だったものを計算し直す
  int ncsek;
  char *csek[QG_MAX_CSEK];
  int csek_count[QG_MAX_CSEK];
  Node *csek_node[QG_MAX_CSEK];
  int ncse;
  int cse_k[QG_MAX_CSE];           // csek の番号
  int cse_reg[QG_MAX_CSE];
  Obj *cse_dep[QG_MAX_CSE][QG_MAX_DEP];
  int cse_ndep[QG_MAX_CSE];
  unsigned cse_valid;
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
// 前に使ったものの次から探す（同じアキュムレーターを使い回すと、並べ替えで動かせない依存ができる）
static int qg_temp(QGen *g) {
  for (int k = 0; k < 3; k++) {
    int r = QG_ACC + 1 + (g->temp_rr + k) % 3;
    if (g->owner[r] == OWN_FREE) {
      g->temp_rr = (r - QG_ACC) % 3;
      g->owner[r] = OWN_TEMP;
      if (g->ntemps < QG_MAX_TEMP)
        g->temps[g->ntemps++] = r;
      return r;
    }
  }
  return qg_alloc_own(g, -1, OWN_TEMP);
}

static void qg_free(QGen *g, int r) {
  if (r >= 0 && r < QG_ACC + 4 && r != QG_ACC)
    g->owner[r] = OWN_FREE;
}

// 式の子の値を使い終わった: 一時の値（アキュムレーター・regfile）は、すぐ返す（長い式でレジスタが足りなくならない
// ように）。変数・定数・読んだ配列の値などは返さない
static void qg_consume(QGen *g, int r) {
  if (r >= 0 && r < QG_ACC + 4 && r != QG_ACC && g->owner[r] == OWN_TEMP)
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
    if (g->pass2 && g->arr_ro[k])
      continue;           // 読むだけの配列の値は、塊の始めに受け取ったもの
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
  g->arr_loaded[j] = true;
  if (g->arr_val[j] >= 0)
    return g->arr_val[j];
  int dst = qg_alloc_own(g, -1, OWN_CACHE);
  if (dst < 0)
    return -1;
  g->nmem++;
  char line[64];
  int s;
  if (g->stored)
    qg_raw(g, "mov -, vw_wait");      // 書き出しが終わってから読む（同じ番地かもしれない）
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

// ばらばらの番地の P[添字]（添字は要素ごとに違ってよい int）の P を表（読むなら gather、書くなら scatter）に足し、
// 番号を返す（*ofs に添字）。P は外の配列か、map(P[lo:len]) を付けたポインタ（GPU に渡す前後に、ARM のキャッシュを
// その範囲で書き出す）
static int qg_scat_entry(QGen *g, Node *addr, Type *elem, bool write, Node **ofs_out) {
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
  int *n = write ? &g->nsct : &g->ngat, max = write ? QG_MAX_SCT : QG_MAX_GAT;
  Obj **objs = write ? g->sct_obj : g->gat_obj;
  int *regs = write ? g->sct_reg : g->gat_reg;
  char **args = write ? g->sct_args : g->gat_args;
  int k = 0;
  while (k < *n && objs[k] != v)
    k++;
  if (k == *n) {
    if (k == max)
      return qg_fail(g, write ? "too many arrays written at scattered indexes" : "too many arrays read at scattered indexes"),
             -1;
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
        return qg_fail(g, write ? "writing a pointer at scattered indexes needs map(tofrom: P[0:n]) (the GPU must know the range)"
                                : "reading a pointer at scattered indexes needs map(to: P[0:n]) (the GPU must know the range)"),
               -1;
      omp_addf(&a, "(void *)(%.*s), (void *)((%.*s) + (%s)), (void *)(unsigned long)((%s) * sizeof(*(%.*s)))", nt->len,
               nt->loc, nt->len, nt->loc, g->cl->map_lo[m], g->cl->map_len[m], nt->len, nt->loc);
    }
    objs[k] = v;
    args[k] = a.p;
    regs[k] = qg_alloc(g, 1);
    (*n)++;
    if (regs[k] < 0)
      return -1;
  }
  *ofs_out = ofs;
  return k;
}

// ばらばらの番地からの読み出し P[添字]。TMU で 16 の要素の番地を一度に読む
static int qg_gather(QGen *g, Node *addr, Type *elem, int cur) {
  Node *ofs;
  int k = qg_scat_entry(g, addr, elem, false, &ofs);
  if (k < 0)
    return -1;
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

// ばらばらの番地への書き込み P[添字] = v。QPU の DMA は番地を要素 0 からしか取らないので、16 の要素ごとに番地の
// ベクトルを回して（rot）その要素を要素 0 にし、VPM の行のその要素 1 語を DMA で書く。動いていない要素は捨てる場所へ
static void qg_newlabel(QGen *g, char *buf, size_t n, const char *what);
static void qg_branch(QGen *g, const char *cond, const char *label);

static int qg_scatter(QGen *g, Node *addr, Type *elem, int v, int cur) {
  Node *ofs;
  int k = qg_scat_entry(g, addr, elem, true, &ofs);
  if (k < 0 || v < 0)
    return -1;
  if (g->dummy_reg < 0) {
    g->dummy_reg = qg_alloc(g, 1);
    g->sct_setup_reg = qg_alloc(g, 1);
    g->sct_su_reg = qg_alloc(g, 0);
    g->sct_rot_reg = qg_alloc(g, -1);
    if (g->sct_rot_reg < 0)
      return -1;
  }
  int ii = qg_expr(g, ofs, cur);
  int ad = qg_temp(g), rot = g->sct_rot_reg, su = g->sct_su_reg;
  if (ii < 0 || ad < 0)
    return -1;
  qg_op(g, "shl", ad, ii, QG_IMM + 2);
  qg_consume(g, ii);
  qg_op(g, "add", ad, ad, g->sct_reg[k]);
  if (cur != QG_ALL) {
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifz", false, ad, g->dummy_reg, -1);
  }
  char line[64];
  int s;
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov r0, %s", qg_name(ad));
  qg_line(g, line, QG_ACC, &ad, 1);
  // 16 の番地が 4 バイトずつ続いて上がっていれば（P[k[i]] の k が並んでいるときなど）、16 語を 1 回の DMA で書く
  char fast[24], done[24];
  qg_newlabel(g, fast, sizeof fast, "sct_run");
  qg_newlabel(g, done, sizeof done, "sct_done");
  int t = qg_temp(g);
  if (t < 0)
    return -1;
  qg_raw(g, "mov r5rep, r0");
  snprintf(line, sizeof line, "shl %s, elem_num, 2", qg_name(t));
  qg_line(g, line, t, NULL, 0);
  snprintf(line, sizeof line, "add %s, %s, r5", qg_name(t), qg_name(t));
  qg_line(g, line, t, &t, 1);
  snprintf(line, sizeof line, "sub.setf -, %s, r0", qg_name(t));
  qg_line(g, line, -1, &t, 1);
  g->flags_mask = -1;
  qg_consume(g, t);
  qg_branch(g, ".allz", fast);
  snprintf(line, sizeof line, "mov %s, %s", qg_name(su), qg_name(g->sct_setup_reg));
  qg_line(g, line, su, &g->sct_setup_reg, 1);
  for (int e = 0; e < 16; e++) {
    if (e == 0)
      qg_raw(g, (snprintf(line, sizeof line, "mov %s, r0", qg_name(rot)), line));
    else
      qg_raw(g, (snprintf(line, sizeof line, "v8min %s, r0, r0 ; rot %d", qg_name(rot), 16 - e), line));
    g->last_w = qg_is_rf(rot) ? rot : -1;
    qg_raw(g, "mov -, vw_wait");
    snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(su));
    qg_line(g, line, -1, &su, 1);
    snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(rot));
    qg_line(g, line, -1, &rot, 1);
    if (e < 15) {
      snprintf(line, sizeof line, "add %s, %s, 8", qg_name(su), qg_name(su));   // VPM の次の要素（X が 1 つ先）
      qg_line(g, line, su, &su, 1);
    }
  }
  qg_branch(g, "", done);
  qg_label(g, fast);
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "mov vw_addr, r0");
  qg_label(g, done);
  qg_consume(g, ad);
  g->nmem += 16;
  g->stored = true;
  qg_forget_arrays(g);
  return v;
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
  if (g->pass2 && g->arr_batch[j]) {
    // VPM の（行の始め + ためた数）行目に書く。DMA はたまってから（qg_flush）
    qg_raw(g, "mov -, vw_wait");
    int src[2] = {g->bvpm_reg[j], g->sub_reg};
    snprintf(line, sizeof line, "add r0, %s, %s", qg_name(src[0]), qg_name(src[1]));
    qg_line(g, line, QG_ACC, src, 2);
    qg_raw(g, "mov vw_setup, r0");
    snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
    qg_line(g, line, -1, &v, 1);
    qg_forget_arrays(g);
    g->arr_written[j] = true;
    return;
  }
  // 前の書き出しの DMA が終わるのを待ってから VPM の行を書き換える（書き出しの DMA は、次の計算と重なって進む）
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, line, -1, &s, 1);
  g->stored = true;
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

// ---- 同じ計算を 2 回しない（CSE） ----
// 変数と定数だけの + - * の式の鍵（"(*f v0x.. v0x..)"）と入力の変数。そうでなければ false
static bool qg_ckey(QGen *g, Node *n, OmpStr *k, Obj **dep, int *ndep) {
  add_type(n);
  FPVal fv;
  int64_t iv;
  if (qg_is_f32(n->ty) && is_const_fp(n, &fv)) {
    omp_addf(k, "f%x", fv.chunk32[0]);
    return true;
  }
  if (qg_is_i32(n->ty) && is_const_expr(n, &iv)) {
    omp_addf(k, "i%x", (uint32_t)iv);
    return true;
  }
  switch (n->kind) {
  case ND_VAR: {
    Obj *v = n->m.var;
    if (!(qg_is_f32(v->ty) || qg_is_i32(v->ty)) || (v->ty->qual & Q_VOLATILE))
      return false;
    for (int i = 0; i < *ndep; i++)
      if (dep[i] == v)
        goto found;
    if (*ndep == QG_MAX_DEP)
      return false;
    dep[(*ndep)++] = v;
  found:
    omp_addf(k, "v%p", (void *)v);
    return true;
  }
  case ND_CAST:
    add_type(n->m.lhs);
    if (!((qg_is_i32(n->ty) && qg_is_i32(n->m.lhs->ty)) || (qg_is_f32(n->ty) && qg_is_f32(n->m.lhs->ty))))
      return false;
    return qg_ckey(g, n->m.lhs, k, dep, ndep);
  case ND_ADD:
  case ND_SUB:
  case ND_MUL: {
    if (!qg_is_f32(n->ty) && !qg_is_i32(n->ty))
      return false;
    OmpStr a = {0}, b = {0};
    bool ok = qg_ckey(g, n->m.lhs, &a, dep, ndep) && qg_ckey(g, n->m.rhs, &b, dep, ndep);
    if (ok) {
      const char *x = a.p, *y = b.p;
      if (n->kind != ND_SUB && strcmp(x, y) > 0)    // + と * は入れ替えても同じ
        x = b.p, y = a.p;
      omp_addf(k, "(%c%c %s %s)", n->kind == ND_ADD ? '+' : n->kind == ND_SUB ? '-' : '*', qg_is_f32(n->ty) ? 'f' : 'i',
               x, y);
    }
    free(a.p);
    free(b.p);
    return ok;
  }
  default:
    return false;
  }
}

// 1 回目の前に: 本体の木で、計算の種類ごとに出てくる数を数える
static void qg_cse_count(QGen *g, Node *n);

static void qg_cse_count_e(QGen *g, Node *e) {
  if (!e)
    return;
  add_type(e);
  if (e->kind == ND_ADD || e->kind == ND_SUB || e->kind == ND_MUL) {
    OmpStr k = {0};
    Obj *dep[QG_MAX_DEP];
    int nd = 0;
    if (qg_ckey(g, e, &k, dep, &nd)) {
      int i = 0;
      while (i < g->ncsek && strcmp(g->csek[i], k.p))
        i++;
      if (i < g->ncsek) {
        g->csek_count[i]++;
        free(k.p);
      } else if (i < QG_MAX_CSEK) {
        g->csek[i] = k.p;
        g->csek_count[i] = 1;
        g->csek_node[i] = e;
        g->ncsek++;
      } else {
        free(k.p);
      }
    } else {
      free(k.p);
    }
  }
  switch (e->kind) {
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
  case ND_SHL: case ND_SHR: case ND_SAR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_LOGAND: case ND_LOGOR: case ND_ASSIGN: case ND_ARITH_ASSIGN: case ND_COMMA: case ND_CHAIN:
  case ND_POST_INCDEC:
    qg_cse_count_e(g, e->m.lhs);
    qg_cse_count_e(g, e->m.rhs);
    break;
  case ND_CAST: case ND_NEG: case ND_POS: case ND_NOT: case ND_BITNOT: case ND_DEREF:
    qg_cse_count_e(g, e->m.lhs);
    break;
  case ND_COND:
    qg_cse_count_e(g, e->ctrl.cond);
    qg_cse_count_e(g, e->ctrl.then);
    qg_cse_count_e(g, e->ctrl.els);
    break;
  case ND_FUNCALL:
    for (Obj *a = e->call.args; a; a = a->param_next)
      qg_cse_count_e(g, a->arg_expr);
    break;
  default:
    break;
  }
}

static void qg_cse_count(QGen *g, Node *n) {
  for (; n; n = n->next) {
    switch (n->kind) {
    case ND_BLOCK:
      qg_cse_count(g, n->blk.body);
      break;
    case ND_EXPR_STMT:
      qg_cse_count_e(g, n->m.lhs);
      break;
    case ND_IF:
      qg_cse_count_e(g, n->ctrl.cond);
      qg_cse_count(g, n->ctrl.then);
      qg_cse_count(g, n->ctrl.els);
      break;
    case ND_FOR:
    case ND_DO:
      if (n->kind == ND_FOR)
        qg_cse_count(g, n->ctrl.for_init);
      qg_cse_count_e(g, n->ctrl.cond);
      if (n->kind == ND_FOR)
        qg_cse_count_e(g, n->ctrl.for_inc);
      qg_cse_count(g, n->ctrl.then);
      break;
    default:
      break;
    }
  }
}

// 2 回以上出るものを選び、レジスタを取る（1 回目・2 回目の始めに）
static void qg_cse_select(QGen *g) {
  g->ncse = 0;
  g->cse_valid = 0;
  for (int i = 0; i < g->ncsek && g->ncse < QG_MAX_CSE; i++) {
    if (g->csek_count[i] < 2)
      continue;
    int c = g->ncse;
    Obj *dep[QG_MAX_DEP];
    int nd = 0;
    OmpStr k = {0};
    qg_ckey(g, g->csek_node[i], &k, dep, &nd);
    free(k.p);
    g->cse_k[c] = i;
    g->cse_ndep[c] = nd;
    memcpy(g->cse_dep[c], dep, sizeof dep);
    g->cse_reg[c] = qg_alloc(g, -1);
    if (g->cse_reg[c] < 0)
      return;
    g->ncse++;
  }
}

// n が選んだものなら、その番号（でなければ -1）
static int qg_cse_find(QGen *g, Node *n) {
  if (!g->ncse || !(n->kind == ND_ADD || n->kind == ND_SUB || n->kind == ND_MUL))
    return -1;
  OmpStr k = {0};
  Obj *dep[QG_MAX_DEP];
  int nd = 0;
  int r = -1;
  if (qg_ckey(g, n, &k, dep, &nd))
    for (int c = 0; c < g->ncse; c++)
      if (!strcmp(g->csek[g->cse_k[c]], k.p))
        r = c;
  free(k.p);
  return r;
}

// 変数 v を書き換えた: v を使う計算は計算し直す
static void qg_cse_kill(QGen *g, Obj *v) {
  for (int c = 0; c < g->ncse; c++)
    for (int i = 0; i < g->cse_ndep[c]; i++)
      if (g->cse_dep[c][i] == v)
        g->cse_valid &= ~(1u << c);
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

// ---- int の掛け算・割り算 ----
// シフトの数 k（0〜31）の小さな即値（QPU のシフトは下の 5 ビットだけを見る: -16 は 16。実機で確かめた）
// ---- 命令の並べ替えと組み合わせ（2026-12-04）----
// QPU は 1 つの命令で add の側と mul の側の 2 つの演算をする。作ったアセンブリ（1 行に 1 つの演算）を、ラベル・分岐
// （と後ろの 3 命令）・特別なレジスタ（vpm・DMA・TMU・SFU・r4・r5・unif など）を使う行で区切った塊ごとに、依存を
// 守って並べ直し、add の側と mul の側を 1 つの命令にまとめる（リスト・スケジューリング）。塊の中の nop は外し、
// regfile を書いてすぐ次で読む所には nop を入れ直す。まとめた命令が組み立てられるか（読む口・書く先）は qpu_asm で
// 1 行ずつ確かめる。組み立てた全体が通らなければ、並べ替えない元のものを使う。SLIMCC_QPU_NO_SCHED=1 で切る。
#define QS_MAX 4096

typedef struct {
  char text[96];
  int kind;           // 0 並べ替える演算、1 nop、2 そのまま（区切り）、3 ラベル
  int side;           // 1 add、2 mul、3 どちらも（mov）
  char dst[8];
  char src[3][8];
  int nsrc;
  bool cond, setf;
} QsLine;

static bool qs_alnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool qs_is_reg(const char *t) {
  return (t[0] == 'r' && t[1] >= '0' && t[1] <= '3' && !t[2]) ||
         ((t[0] == 'r') && (t[1] == 'a' || t[1] == 'b') && (t[2] >= '0' && t[2] <= '9'));
}

static bool qs_is_rf(const char *t) {
  return t[0] == 'r' && (t[1] == 'a' || t[1] == 'b') && (t[2] >= '0' && t[2] <= '9');
}

// 1 行を読む。並べ替えられる演算かを決める
static void qs_parse(QsLine *l, const char *s, size_t n) {
  memset(l, 0, sizeof *l);
  if (n >= sizeof l->text)
    n = sizeof l->text - 1;
  memcpy(l->text, s, n);
  l->text[n] = '\0';
  l->kind = 2;
  if (n && l->text[n - 1] == ':') {
    l->kind = 3;
    return;
  }
  if (!strcmp(l->text, "nop")) {
    l->kind = 1;
    return;
  }
  if (strchr(l->text, ';'))
    return;
  static const char *const special[] = {"vpm", "vw_", "vr_", "unif", "tmu", "sfu", "r4", "r5", "mutex", "host_int",
                                        "varying", "ldi", "brr", "sacq", "srel", "nop"};
  for (size_t i = 0; i < sizeof special / sizeof *special; i++)
    if (strstr(l->text, special[i]))
      return;
  char op[24];
  int k = 0;
  const char *p = l->text;
  while (*p && *p != ' ' && k < (int)sizeof op - 1)
    op[k++] = *p++;
  op[k] = '\0';
  l->cond = strstr(op, ".if") != NULL;
  l->setf = strstr(op, ".setf") != NULL;
  char *dot = strchr(op, '.');
  if (dot)
    *dot = '\0';
  static const char *const addops[] = {"fadd", "fsub", "fmin", "fmax", "fminabs", "fmaxabs", "ftoi", "itof", "add",
                                       "sub", "shr", "asr", "ror", "shl", "min", "max", "and", "or", "xor", "not",
                                       "clz"};
  static const char *const mulops[] = {"fmul", "mul24", "v8muld", "v8min", "v8max"};
  for (size_t i = 0; i < sizeof addops / sizeof *addops; i++)
    if (!strcmp(op, addops[i]))
      l->side = 1;
  for (size_t i = 0; i < sizeof mulops / sizeof *mulops; i++)
    if (!strcmp(op, mulops[i]))
      l->side = 2;
  if (!strcmp(op, "mov"))
    l->side = 3;
  if (!l->side)
    return;
  // オペランド
  char tok[4][16];
  int nt = 0;
  while (*p && nt < 4) {
    while (*p == ' ' || *p == ',')
      p++;
    int m = 0;
    while (*p && *p != ',' && *p != ' ' && m < 15)
      tok[nt][m++] = *p++;
    tok[nt][m] = '\0';
    if (m)
      nt++;
  }
  if (nt < 2)
    return;
  if (strcmp(tok[0], "-")) {
    if (!qs_is_reg(tok[0]))
      return;
    snprintf(l->dst, sizeof l->dst, "%s", tok[0]);
  }
  for (int i = 1; i < nt; i++)
    if (qs_is_reg(tok[i]))
      snprintf(l->src[l->nsrc++], sizeof l->src[0], "%s", tok[i]);
  l->kind = 0;
}

static bool qs_reads(const QsLine *l, const char *r) {
  for (int i = 0; i < l->nsrc; i++)
    if (!strcmp(l->src[i], r))
      return true;
  // 条件付きで書くものは、書かない要素で前の値を残す（読むのと同じ）
  return l->cond && l->dst[0] && !strcmp(l->dst, r);
}

// j（前）の後に i を置くときの最小の間（命令の数。0 なら同じ命令に入れてよい）。依存がなければ -1
static int qs_dep(const QsLine *j, const QsLine *i) {
  int d = -1;
  if (j->dst[0] && qs_reads(i, j->dst))
    d = qs_is_rf(j->dst) ? 2 : 1;          // regfile は 1 命令あける
  if (j->dst[0] && !strcmp(j->dst, i->dst) && d < 1)
    d = 1;
  if (j->setf && (i->cond || i->setf) && d < 1)
    d = 1;
  if (i->dst[0] && qs_reads(j, i->dst) && d < 0)
    d = 0;                                 // 前が読む所を書く: 同じ命令なら前の値を読む
  if (j->cond && i->setf && d < 0)
    d = 0;
  return d;
}

// a（add の側）と m（mul の側）を 1 つの命令にした行が組み立てられるか
static bool qs_pair_text(const QsLine *a, const QsLine *m, char *out, size_t n) {
  if (m->setf)
    return false;
  snprintf(out, n, "%s ; %s", a->text, m->text);
  uint32_t *w;
  char err[160];
  int r = qpu_asm(out, &w, err, sizeof err);
  if (r < 0)
    return false;
  free(w);
  return r == 1;
}

// 書き出す行と、その命令が書いた regfile（あれば 2 つまで）
typedef struct {
  OmpStr *out;
  char wrote[2][8];      // 直前の命令が書いた regfile
} QsOut;

static void qs_emit(QsOut *o, const char *text, const char *w1, const char *w2) {
  omp_add(o->out, text);
  omp_add(o->out, "\n");
  snprintf(o->wrote[0], 8, "%s", w1 && qs_is_rf(w1) ? w1 : "");
  snprintf(o->wrote[1], 8, "%s", w2 && qs_is_rf(w2) ? w2 : "");
}

// 区切りの行・ラベルの前に、その行が直前の命令の書いた regfile を読むなら nop（区切りの行は名前が出ていれば読むとみなす）
static void qs_guard(QsOut *o, const char *text) {
  for (int k = 0; k < 2; k++) {
    const char *w = o->wrote[k];
    if (!w[0])
      continue;
    for (const char *p = strstr(text, w); p; p = strstr(p + 1, w))
      if (!qs_alnum(p[strlen(w)]) && (p == text || !qs_alnum(p[-1]))) {
        qs_emit(o, "nop", NULL, NULL);
        return;
      }
  }
}

// i を命令 c に置けるか（first が同じ命令に入れる相手。なければ -1）
static bool qs_ready(QsOut *o, QsLine *L, const int *cyc, int i, int c, int first) {
  for (int j = 0; j < i; j++) {
    int d = qs_dep(&L[j], &L[i]);
    if (d < 0)
      continue;
    if (j == first) {
      if (d > 0)
        return false;
    } else if (cyc[j] < 0 || cyc[j] + d > c)
      return false;
  }
  if (first > i && qs_dep(&L[i], &L[first]) > 0)
    return false;
  if (c == 0)
    for (int s = 0; s < L[i].nsrc; s++)
      for (int k = 0; k < 2; k++)
        if (o->wrote[k][0] && !strcmp(L[i].src[s], o->wrote[k]))
          return false;
  return true;
}

static void qs_block(QsOut *o, QsLine *L, int n) {
  int *cyc = malloc(sizeof(int) * (size_t)n), *height = malloc(sizeof(int) * (size_t)n);
  bool *tried = malloc((size_t)n);
  // 終わりまでの最も長い道（優先の順）
  for (int i = n - 1; i >= 0; i--) {
    height[i] = 1;
    for (int k = i + 1; k < n; k++) {
      int d = qs_dep(&L[i], &L[k]);
      if (d >= 0 && height[k] + d > height[i])
        height[i] = height[k] + d;
    }
    cyc[i] = -1;
  }
  int done = 0;
  for (int c = 0; done < n; c++) {
    int first = -1;
    for (int i = 0; i < n; i++)
      if (cyc[i] < 0 && qs_ready(o, L, cyc, i, c, -1) && (first < 0 || height[i] > height[first]))
        first = i;
    if (first < 0) {
      qs_emit(o, "nop", NULL, NULL);
      continue;
    }
    // 組む相手: 側が違い、同じ命令に置けるもの。高いものから試す
    memset(tried, 0, (size_t)n);
    char t[200];
    int second = -1;
    for (int tries = 0; tries < 6 && second < 0; tries++) {
      int best = -1;
      for (int i = 0; i < n; i++) {
        if (cyc[i] >= 0 || i == first || tried[i])
          continue;
        const QsLine *a = &L[first], *b = &L[i];
        if (!((a->side & 1 && b->side & 2) || (a->side & 2 && b->side & 1)))
          continue;
        if (qs_ready(o, L, cyc, i, c, first) && (best < 0 || height[i] > height[best]))
          best = i;
      }
      if (best < 0)
        break;
      tried[best] = true;
      const QsLine *a = &L[first], *b = &L[best];
      if (((a->side & 1) && (b->side & 2) && qs_pair_text(a, b, t, sizeof t)) ||
          ((b->side & 1) && (a->side & 2) && qs_pair_text(b, a, t, sizeof t)))
        second = best;
    }
    cyc[first] = c;
    done++;
    if (second >= 0) {
      cyc[second] = c;
      done++;
      qs_emit(o, t, L[first].dst, L[second].dst);
    } else
      qs_emit(o, L[first].text, L[first].dst, NULL);
  }
  free(cyc);
  free(height);
  free(tried);
}

// 分岐の遅延の 3 命令を埋める: ループの戻りの分岐 brr.anynz -, L の後ろの nop に、L の先頭の命令を写し、分岐の先を
// 写した分の後ろ（新しいラベル）にする。写した命令はループを出るときにも動くので、写せるのは
//   - アキュムレーターだけに書き、ループを出た後でその値を読む前に書き直すもの（道をたどって確かめる）
//   - 条件 .ifnz で書くもの（brr.anynz が落ちるのはすべての要素の Z が立っているときなので、どれも書かない）
// で、フラグを変えず、特別なレジスタを使わないもの。
static int fd_nlines;
static const char **fd_lines;
static bool *fd_vis;      // 1 回の問い合わせでたどった飛び先（輪になった道を 2 回たどらない）

static size_t fd_len(int i) {
  return strcspn(fd_lines[i], "\n");
}

static bool fd_is_label(int i) {
  size_t n = fd_len(i);
  return n && fd_lines[i][n - 1] == ':';
}

static int fd_find_label(const char *name, size_t n) {
  for (int i = 0; i < fd_nlines; i++)
    if (fd_len(i) == n + 1 && !strncmp(fd_lines[i], name, n) && fd_lines[i][n] == ':')
      return i;
  return -1;
}

// 行 i に名前 r（アキュムレーター）が出るか。書くだけ（条件なしで先頭のオペランド、ほかに出ない）なら 2、
// 読むなら 1、出ないなら 0
static int fd_use(int i, const char *r) {
  size_t n = fd_len(i);
  const char *s = fd_lines[i];
  int res = 0;
  const char *part = s;
  while (part < s + n) {
    const char *e = memchr(part, ';', (size_t)(s + n - part));
    if (!e)
      e = s + n;
    // オペランドを順に
    const char *p = part;
    while (p < e && *p == ' ')
      p++;
    const char *op = p;
    while (p < e && *p != ' ')
      p++;
    bool cond = false;
    for (const char *c = op; c < p - 2; c++)
      if (c[0] == '.' && c[1] == 'i' && c[2] == 'f')
        cond = true;
    int idx = 0;
    while (p < e) {
      while (p < e && (*p == ' ' || *p == ','))
        p++;
      const char *t = p;
      while (p < e && *p != ',' && *p != ' ')
        p++;
      if (t == p)
        break;
      if ((size_t)(p - t) == strlen(r) && !strncmp(t, r, (size_t)(p - t))) {
        if (idx == 0 && !cond) {
          if (!res)
            res = 2;
        } else
          return 1;
      }
      idx++;
    }
    part = e + 1;
  }
  return res;
}

// 行 i から先で、アキュムレーター r を読む前に必ず書き直すか（depth は分岐をたどる深さ）
static bool fd_dead(int i, const char *r, int depth) {
  if (i < fd_nlines) {
    if (fd_vis[i])
      return true;          // 前にたどった所（そこから先は調べている）
    fd_vis[i] = true;
  }
  for (; i < fd_nlines; i++) {
    if (fd_is_label(i))
      continue;
    if (!strncmp(fd_lines[i], "brr", 3)) {
      // 遅延の 3 命令の後、飛ぶ先と（条件付きなら）続き
      if (depth > 32)
        return false;
      int k = i + 1, m = 0;
      for (; k < fd_nlines && m < 3; k++) {
        if (fd_is_label(k))
          continue;
        int u = fd_use(k, r);
        if (u == 1)
          return false;
        if (u == 2)
          return true;
        m++;
      }
      const char *c = strchr(fd_lines[i], ',');
      if (!c || c > fd_lines[i] + fd_len(i))
        return false;
      c++;
      while (*c == ' ')
        c++;
      size_t n = fd_len(i) - (size_t)(c - fd_lines[i]);
      int t = fd_find_label(c, n);
      if (t < 0 || !fd_dead(t, r, depth + 1))
        return false;
      if (!strncmp(fd_lines[i], "brr ", 4) || !strncmp(fd_lines[i], "brr -", 5))
        return true;                 // 条件なしの分岐
      i = k - 1;
      depth++;
      continue;
    }
    int u = fd_use(i, r);
    if (u == 1)
      return false;
    if (u == 2)
      return true;
  }
  return true;                       // 終わり（thrend の後）
}

// 写せる命令か（exit はループを出たときに続く行）
static bool fd_movable(int i, int exit) {
  const char *s = fd_lines[i];
  size_t n = fd_len(i);
  char buf[160];
  if (n >= sizeof buf || fd_is_label(i) || !strncmp(s, "brr", 3) || !strncmp(s, "nop", 3) || !strncmp(s, "ldi", 3))
    return false;
  memcpy(buf, s, n);
  buf[n] = '\0';
  static const char *const special[] = {"vpm", "vw_", "vr_", "unif", "tmu", "sfu", "r4", "r5", "mutex", "host_int",
                                        "varying", "thrend", "rot", ".setf", "sacq", "srel", "elem_num", "qpu_num"};
  for (size_t k = 0; k < sizeof special / sizeof *special; k++)
    if (strstr(buf, special[k]))
      return false;
  for (char *part = buf; part;) {
    char *e = strchr(part, ';');
    if (e)
      *e = '\0';
    char *p = part;
    while (*p == ' ')
      p++;
    char *op = p;
    while (*p && *p != ' ')
      p++;
    char save = *p;
    *p = '\0';
    bool ifnz = strstr(op, ".ifnz") != NULL, cond = strstr(op, ".if") != NULL;
    *p = save;
    while (*p == ' ')
      p++;
    char d[8];
    int m = 0;
    while (p[m] && p[m] != ',' && p[m] != ' ' && m < 7)
      m++;
    snprintf(d, sizeof d, "%.*s", m, p);
    if (strcmp(d, "-") && !ifnz) {
      bool acc = d[0] == 'r' && d[1] >= '0' && d[1] <= '3' && !d[2];
      memset(fd_vis, 0, (size_t)fd_nlines);
      if (!acc || cond || !fd_dead(exit, d, 0))
        return false;
    }
    part = e ? e + 1 : NULL;
  }
  return true;
}

static char *qg_fill_delay(const char *src) {
  int cap = 64;
  fd_nlines = 0;
  fd_lines = malloc(sizeof(char *) * cap);
  for (const char *p = src; *p;) {
    if (fd_nlines == cap)
      fd_lines = realloc(fd_lines, sizeof(char *) * (cap *= 2));
    fd_lines[fd_nlines++] = p;
    const char *e = strchr(p, '\n');
    p = e ? e + 1 : p + strlen(p);
  }
  fd_vis = malloc((size_t)fd_nlines + 1);
  // 決める: 分岐の行ごとに、写す数 k と、ラベルを置く行
  int *kk = calloc((size_t)fd_nlines + 1, sizeof(int)), *lab_at = calloc((size_t)fd_nlines + 1, sizeof(int));
  bool any = false;
  for (int i = 0; i + 3 < fd_nlines; i++) {
    if (strncmp(fd_lines[i], "brr.anynz -, ", 13) || strncmp(fd_lines[i + 1], "nop\n", 4) ||
        strncmp(fd_lines[i + 2], "nop\n", 4) || strncmp(fd_lines[i + 3], "nop\n", 4))
      continue;
    int t = fd_find_label(fd_lines[i] + 13, fd_len(i) - 13);
    if (t < 0 || t >= i)
      continue;
    int k = 0;
    while (k < 3 && t + 1 + k < i && !fd_is_label(t + 1 + k) && !lab_at[t + 1 + k] && fd_movable(t + 1 + k, i + 4))
      k++;
    if (k) {
      kk[i] = k;
      lab_at[t + 1 + k] = i + 1;    // ここに置くラベルは、分岐 i の番号
      any = true;
    }
  }
  OmpStr out = {0};
  if (any)
    for (int i = 0; i < fd_nlines; i++) {
      if (lab_at[i])
        omp_addf(&out, "dslot%d:\n", lab_at[i] - 1);
      if (kk[i]) {
        int t = fd_find_label(fd_lines[i] + 13, fd_len(i) - 13);
        omp_addf(&out, "brr.anynz -, dslot%d\n", i);
        for (int m = 0; m < 3 - kk[i]; m++)
          omp_add(&out, "nop\n");
        for (int m = 0; m < kk[i]; m++)
          omp_addf(&out, "%.*s\n", (int)fd_len(t + 1 + m), fd_lines[t + 1 + m]);
        i += 3;
        continue;
      }
      omp_addf(&out, "%.*s\n", (int)fd_len(i), fd_lines[i]);
    }
  free(kk);
  free(lab_at);
  free(fd_lines);
  free(fd_vis);
  return any ? out.p : NULL;
}

// regfile の A・B の割り当てを直す: 並べ替えで組みたい 2 つの演算が同じ側の regfile を読むと組めない（A・B から
// 1 つずつしか読めない）。近くにあり add と mul に分かれる演算どうしが読むレジスタ（ループの中ほど重く数える）を、
// 違う側に置く。1 つの命令が一緒に読むレジスタ（違う側でないと読めない）・一緒に書くレジスタは、組にして一緒に
// 動かす。小さな即値・elem_num・qpu_num と一緒に読むものは動かさない。名前を付け直した文を返す（NULL なら直さない）
#define QF_NREG 64

static int qf_reg_at(const char *p, const char *line) {
  if (p > line && qs_alnum(p[-1]))
    return -1;
  if (p[0] != 'r' || (p[1] != 'a' && p[1] != 'b') || p[2] < '0' || p[2] > '9')
    return -1;
  int n = p[2] - '0', m = 3;
  if (p[3] >= '0' && p[3] <= '9')
    n = n * 10 + p[3] - '0', m = 4;
  if (qs_alnum(p[m]) || n > 31)
    return -1;
  return (p[1] == 'b') * 32 + n;
}

typedef struct {
  int reads[4], nreads;     // この部分（; で分けたもの）が読む regfile
  int dst;                  // 書く regfile（-1）
  bool special_a, special_b;  // A・B の読み出しの枠をほかが使う（小さな即値・rot・qpu_num は B、elem_num は A）
} QfPart;

static void qf_part(QfPart *q, const char *s, const char *e) {
  memset(q, 0, sizeof *q);
  q->dst = -1;
  const char *p = s;
  while (p < e && *p == ' ')
    p++;
  const char *op = p;
  while (p < e && *p != ' ')
    p++;
  bool first = true;
  bool is_ldi = !strncmp(op, "ldi", 3) && op[3] == ' ';
  bool is_br = !strncmp(op, "brr", 3);
  while (p < e) {
    while (p < e && (*p == ' ' || *p == ','))
      p++;
    const char *t = p;
    while (p < e && *p != ',' && *p != ' ')
      p++;
    if (t == p)
      break;
    int r = qf_reg_at(t, s);
    if (first) {
      first = false;
      if (r >= 0)
        q->dst = r;
      continue;
    }
    if (is_ldi || is_br)
      continue;
    if (r >= 0) {
      if (q->nreads < 4)
        q->reads[q->nreads++] = r;
    } else if (!strncmp(t, "elem_num", 8))
      q->special_b = true;          // elem_num は A の 38 番を読む: 一緒に読む regfile は B に
    else if (!strncmp(t, "qpu_num", 7))
      q->special_a = true;
    else if ((*t >= '0' && *t <= '9') || *t == '-' || *t == '.')
      q->special_a = true;          // 小さな即値は B の枠: 一緒に読む regfile は A に
  }
}

static char *qg_regfiles(const char *src) {
  int w[QF_NREG][QF_NREG];
  memset(w, 0, sizeof w);
  int hard[QF_NREG][QF_NREG];
  memset(hard, 0, sizeof hard);     // 1: 違う側でなければならない、2: 同じ側（動かさない組）
  int fixed[QF_NREG];
  bool used[QF_NREG] = {0};
  for (int i = 0; i < QF_NREG; i++)
    fixed[i] = -1;
  // 行に分け、ループの深さを数える
  int nl = 0, cap = 64;
  const char **ls = malloc(sizeof(char *) * cap);
  for (const char *p = src; *p;) {
    if (nl == cap)
      ls = realloc(ls, sizeof(char *) * (cap *= 2));
    ls[nl++] = p;
    const char *e = strchr(p, '\n');
    p = e ? e + 1 : p + strlen(p);
  }
  int *depth = calloc((size_t)nl + 1, sizeof(int));
  for (int i = 0; i < nl; i++)
    if (!strncmp(ls[i], "brr", 3)) {
      const char *c = strchr(ls[i], ',');
      if (!c)
        continue;
      c++;
      while (*c == ' ')
        c++;
      size_t n = strcspn(c, "\n");
      for (int k = 0; k < i; k++)
        if (!strncmp(ls[k], c, n) && ls[k][n] == ':')
          for (int m = k; m <= i; m++)
            depth[m]++;
    }
  QfPart *parts = calloc((size_t)nl * 2, sizeof(QfPart));
  int *side = calloc((size_t)nl, sizeof(int));
  for (int i = 0; i < nl; i++) {
    const char *e = ls[i] + strcspn(ls[i], "\n");
    const char *semi = memchr(ls[i], ';', (size_t)(e - ls[i]));
    qf_part(&parts[2 * i], ls[i], semi ? semi : e);
    if (semi) {
      const char *s2 = semi + 1;
      while (*s2 == ' ')
        s2++;
      if (strncmp(s2, "rot", 3))
        qf_part(&parts[2 * i + 1], s2, e);
      else
        parts[2 * i].special_a = true;
    } else
      parts[2 * i + 1].dst = -1;
    // 1 つの命令の中の決まり
    int rd[8], nr = 0;
    bool sa = false, sb = false;
    for (int h = 0; h < 2; h++) {
      QfPart *q = &parts[2 * i + h];
      for (int k = 0; k < q->nreads; k++)
        rd[nr++] = q->reads[k];
      sa |= q->special_a;
      sb |= q->special_b;
      if (q->dst >= 0)
        used[q->dst] = true;
    }
    for (int k = 0; k < nr; k++) {
      used[rd[k]] = true;
      if (sa)
        fixed[rd[k]] = rd[k] / 32;    // 今の側のまま（組み立てられていたので、それで合っている）
      if (sb)
        fixed[rd[k]] = rd[k] / 32;
      for (int m = 0; m < nr; m++)
        if (rd[k] != rd[m])
          hard[rd[k]][rd[m]] = 1;
    }
    int d0 = parts[2 * i].dst, d1 = parts[2 * i + 1].dst;
    if (d0 >= 0 && d1 >= 0 && d0 != d1)
      hard[d0][d1] = hard[d1][d0] = 1;
    // 並べ替えて組みたい相手: 1 つの演算の行で、add か mul か
    QsLine L;
    size_t len = strcspn(ls[i], "\n");
    qs_parse(&L, ls[i], len);
    side[i] = L.kind == 0 ? L.side : 0;
  }
  // 近い行の組: 側が違い（mov はどちらにも）、間にラベル・分岐がない
  for (int i = 0; i < nl; i++) {
    if (!side[i])
      continue;
    for (int k = i + 1; k < nl && k <= i + 4; k++) {
      if (!side[k]) {
        if (ls[k][strcspn(ls[k], "\n") - 1] == ':' || !strncmp(ls[k], "brr", 3))
          break;
        continue;
      }
      if (!((side[i] & 1 && side[k] & 2) || (side[i] & 2 && side[k] & 1)))
        continue;
      int wt = 1;
      for (int d = 0; d < depth[i] && d < 3; d++)
        wt *= 16;
      QfPart *a = &parts[2 * i], *b = &parts[2 * k];
      for (int x = 0; x < a->nreads; x++)
        for (int y = 0; y < b->nreads; y++)
          if (a->reads[x] != b->reads[y]) {
            w[a->reads[x]][b->reads[y]] += wt;
            w[b->reads[y]][a->reads[x]] += wt;
          }
      if (a->dst >= 0 && b->dst >= 0 && a->dst != b->dst) {
        w[a->dst][b->dst] += wt;
        w[b->dst][a->dst] += wt;
      }
    }
  }
  free(parts);
  free(side);
  free(depth);
  free(ls);
  // 組（違う側でなければならないレジスタのつながり）ごとに、側を入れ替えるかを決める
  int comp[QF_NREG], ncomp = 0;
  for (int i = 0; i < QF_NREG; i++)
    comp[i] = -1;
  bool comp_fixed[QF_NREG] = {0};
  for (int i = 0; i < QF_NREG; i++) {
    if (!used[i] || comp[i] >= 0)
      continue;
    int stack[QF_NREG], sp = 0;
    stack[sp++] = i;
    comp[i] = ncomp;
    while (sp) {
      int r = stack[--sp];
      if (fixed[r] >= 0)
        comp_fixed[ncomp] = true;
      for (int v = 0; v < QF_NREG; v++)
        if (hard[r][v] && used[v] && comp[v] < 0) {
          comp[v] = ncomp;
          stack[sp++] = v;
        }
    }
    ncomp++;
  }
  int file[QF_NREG];
  for (int i = 0; i < QF_NREG; i++)
    file[i] = i / 32;
  for (int iter = 0; iter < 8; iter++) {
    bool changed = false;
    for (int c = 0; c < ncomp; c++) {
      if (comp_fixed[c])
        continue;
      int gain = 0, na = 0, nb = 0;
      for (int r = 0; r < QF_NREG; r++) {
        if (!used[r])
          continue;
        if (comp[r] == c) {
          for (int v = 0; v < QF_NREG; v++)
            if (used[v] && comp[v] != c && w[r][v])
              gain += file[v] == file[r] ? w[r][v] : -w[r][v];
        } else if (file[r])
          nb++;
        else
          na++;
      }
      // 入れ替えた後に 32 個に収まるか
      int ca = 0, cb = 0;
      for (int r = 0; r < QF_NREG; r++)
        if (used[r] && comp[r] == c) {
          if (file[r])
            ca++;      // 入れ替えると A に来る数 = 今 B にある数
          else
            cb++;
        }
      if (gain > 0 && na + ca <= 32 && nb + cb <= 32) {
        for (int r = 0; r < QF_NREG; r++)
          if (used[r] && comp[r] == c)
            file[r] = !file[r];
        changed = true;
      }
    }
    if (!changed)
      break;
  }
  // 名前を付け直す（側ごとに、元の番号の順）
  int map[QF_NREG], next[2] = {0, 0};
  bool any = false;
  for (int r = 0; r < QF_NREG; r++)
    map[r] = r;
  for (int r = 0; r < QF_NREG; r++)
    if (used[r] && file[r] != r / 32)
      any = true;
  if (!any)
    return NULL;
  for (int r = 0; r < QF_NREG; r++)
    if (used[r])
      map[r] = file[r] * 32 + next[file[r]]++;
  OmpStr out = {0};
  for (const char *p = src; *p;) {
    int r = qf_reg_at(p, src);
    if (r >= 0) {
      omp_addf(&out, "r%c%d", map[r] >= 32 ? 'b' : 'a', map[r] % 32);
      p += r % 32 >= 10 ? 4 : 3;
    } else {
      char c[2] = {*p, 0};
      omp_add(&out, c);
      p++;
    }
  }
  return out.p;
}

static char *qg_schedule(const char *src) {
  int cap = 64, n = 0;
  QsLine *L = malloc(sizeof(QsLine) * cap);
  for (const char *s = src; *s;) {
    const char *e = strchr(s, '\n');
    size_t len = e ? (size_t)(e - s) : strlen(s);
    if (n == cap)
      L = realloc(L, sizeof(QsLine) * (cap *= 2));
    qs_parse(&L[n++], s, len);
    s += len + (e != NULL);
  }
  // 分岐の後ろの 3 命令は動かさない
  for (int i = 0; i < n; i++)
    if (!strncmp(L[i].text, "brr", 3))
      for (int k = i + 1, m = 0; k < n && m < 3; k++)
        if (L[k].kind != 3) {
          L[k].kind = 2;
          m++;
        }
  OmpStr out = {0};
  QsOut o = {&out, {"", ""}};
  for (int i = 0; i < n;) {
    if (L[i].kind == 2 || L[i].kind == 3) {
      qs_guard(&o, L[i].text);
      if (L[i].kind == 3) {
        omp_add(&out, L[i].text);
        omp_add(&out, "\n");
      } else {
        // 区切りの行が書く regfile（名前が出ているものは書くとみなす。先頭のオペランド）
        char d[8] = "";
        const char *p = strchr(L[i].text, ' ');
        if (p) {
          while (*p == ' ')
            p++;
          int m = 0;
          while (p[m] && p[m] != ',' && p[m] != ' ' && m < 7)
            m++;
          snprintf(d, sizeof d, "%.*s", m, p);
        }
        qs_emit(&o, L[i].text, d, NULL);
      }
      i++;
      continue;
    }
    // 塊: 並べ替える演算と nop の続き
    int j = i;
    while (j < n && (L[j].kind == 0 || L[j].kind == 1) && j - i < QS_MAX)
      j++;
    QsLine *B = malloc(sizeof(QsLine) * (size_t)(j - i));
    int nb = 0;
    for (int k = i; k < j; k++)
      if (L[k].kind == 0)
        B[nb++] = L[k];
    if (nb)
      qs_block(&o, B, nb);
    else
      for (int k = i; k < j; k++)
        qs_emit(&o, "nop", NULL, NULL);
    free(B);
    i = j;
  }
  free(L);
  return out.p;
}

static int qg_shamt(QGen *g, int k) {
  return qg_const(g, (uint32_t)(k <= 15 ? k : k - 32));
}

// 32 ビットの掛け算（積の下 32 ビット。符号のあるなしで同じ）。mul24 は下 24 ビットどうしの積の下 32 ビット
// （実機で確かめた）なので、16 ビットずつに分ける: a * b = alo * blo + ((ahi * blo + alo * bhi) << 16)。
// bc は b が定数ならその値（0x10000 より小さければ bhi を省く）、でなければ -1。a は返し、b は返さない
static int qg_mul32(QGen *g, int a, int b, int64_t bc) {
  if (a < 0 || b < 0)
    return -1;
  int m = qg_const(g, 0xffffu), s16 = qg_shamt(g, 16);
  int alo = qg_temp(g), ahi = qg_temp(g);
  if (alo < 0 || ahi < 0 || m < 0)
    return -1;
  qg_op(g, "and", alo, a, m);
  qg_op(g, "shr", ahi, a, s16);
  qg_consume(g, a);
  if (bc >= 0 && bc < 0x10000) {
    qg_op(g, "mul24", ahi, ahi, b);
    qg_op(g, "shl", ahi, ahi, s16);
    qg_op(g, "mul24", alo, alo, b);
  } else {
    int blo = qg_temp(g), bhi = qg_temp(g);
    if (blo < 0 || bhi < 0)
      return -1;
    qg_op(g, "and", blo, b, m);
    qg_op(g, "shr", bhi, b, s16);
    qg_op(g, "mul24", ahi, ahi, blo);
    qg_op(g, "mul24", bhi, alo, bhi);
    qg_op(g, "add", ahi, ahi, bhi);
    qg_op(g, "shl", ahi, ahi, s16);
    qg_op(g, "mul24", alo, alo, blo);
    qg_consume(g, blo);
    qg_consume(g, bhi);
  }
  qg_op(g, "add", alo, alo, ahi);
  qg_consume(g, ahi);
  return alo;
}

// 符号なしの 32 ビットを float に（近い値。itof は符号ありなので、半分にして 2 倍し、下の 1 ビットを足す）。x は返さない
static int qg_u2f(QGen *g, int x) {
  int f = qg_temp(g), l = qg_temp(g);
  if (x < 0 || f < 0 || l < 0)
    return -1;
  qg_op(g, "shr", f, x, QG_IMM + 1);
  qg_op(g, "itof", f, f, -1);
  qg_op(g, "fadd", f, f, f);
  qg_op(g, "and", l, x, QG_IMM + 1);
  qg_op(g, "itof", l, l, -1);
  qg_op(g, "fadd", f, f, l);
  qg_consume(g, l);
  return f;
}

// int・unsigned → float（C と同じく近いほうへ、ちょうど中間なら偶数へ丸める）。QPU の itof は 0 の方向へ切り捨てる
// （実機で確かめた）ので、整数のうちに 24 ビットに丸めてから itof する。大きさ m の上位の 24 ビットより下（mask）を、
// mask / 2 と残す最下位のビットを足してから落とす。2^31 以上は半分にして itof し 2 倍する（2 倍はいつも正確）
static void qg_uge_flags(QGen *g, int x, int y);

static int qg_i2f(QGen *g, int x, bool uns) {
  int m = qg_temp(g), sh = qg_temp(g), mk = qg_temp(g), t = qg_temp(g), sg = -1;
  if (x < 0 || m < 0 || sh < 0 || mk < 0 || t < 0)
    return -1;
  if (uns) {
    qg_op(g, "mov", m, x, -1);
  } else {
    sg = qg_temp(g);
    if (sg < 0)
      return -1;
    qg_op(g, "asr", t, x, qg_shamt(g, 31));   // 負なら -1
    qg_op(g, "xor", m, x, t);
    qg_op(g, "sub", m, m, t);             // |x|（INT_MIN は 0x80000000 のまま）
    qg_op(g, "and", sg, x, qg_const(g, 0x80000000u));
  }
  qg_op(g, "clz", sh, m, -1);
  qg_op(g, "sub", sh, QG_IMM + 8, sh);
  qg_op(g, "max", sh, sh, QG_IMM + 0);   // 落とすビットの数（0..8）
  qg_op(g, "shl", mk, QG_IMM + 1, sh);
  qg_op(g, "sub", mk, mk, QG_IMM + 1);   // 落とすビット
  qg_op(g, "shr", t, m, sh);
  qg_op(g, "and", t, t, QG_IMM + 1);
  qg_op(g, "and", t, t, mk);             // 残す最下位のビット（落とすものがなければ 0）
  qg_op(g, "shr", sh, mk, QG_IMM + 1);
  qg_op(g, "add", t, t, sh);
  qg_op(g, "add", t, m, t);
  qg_op(g, "not", mk, mk, -1);
  qg_op(g, "and", t, t, mk);             // 丸めた値（2^32 にあふれたら 0）
  qg_op(g, "itof", mk, t, -1);
  qg_op(g, "shr", sh, t, QG_IMM + 1);
  qg_op(g, "itof", sh, sh, -1);
  qg_op(g, "fadd", sh, sh, sh);
  qg_op2(g, "mov", "", true, -1, t, -1);  // N: 2^31 以上
  qg_op2(g, "mov", ".ifn", false, mk, sh, -1);
  g->flags_mask = -1;
  if (uns) {
    qg_uge_flags(g, m, qg_const(g, 0xffffff80u));   // ここから上は 2^32 に丸める
    qg_op2(g, "mov", ".ifz", false, mk, qg_const(g, 0x4f800000u), -1);
  } else {
    qg_op(g, "or", mk, mk, sg);
    qg_consume(g, sg);
  }
  qg_consume(g, x);
  qg_consume(g, m);
  qg_consume(g, sh);
  qg_consume(g, t);
  return mk;
}

// float → unsigned（0 の方向へ切り捨て）: 2^31 以上は 2^31 を引いて ftoi し、上のビットを立てる
static int qg_f2u(QGen *g, int f) {
  int h = qg_temp(g), t = qg_temp(g), c = qg_const(g, 0x4f000000u);    // 2^31
  if (f < 0 || h < 0 || t < 0 || c < 0)
    return -1;
  qg_op(g, "fsub", h, f, c);
  qg_op(g, "ftoi", h, h, -1);
  qg_op(g, "xor", h, h, qg_const(g, 0x80000000u));
  qg_op(g, "ftoi", t, f, -1);
  qg_op2(g, "fsub", "", true, -1, f, c);      // N: 2^31 より小さい
  qg_op2(g, "mov", ".ifnn", false, t, h, -1);
  g->flags_mask = -1;
  qg_consume(g, f);
  qg_consume(g, h);
  return t;
}

// フラグを「x >= y（符号なし）の要素で Z」にする
static void qg_uge_flags(QGen *g, int x, int y) {
  int sx = qg_temp(g), sy = qg_temp(g), hb = qg_const(g, 0x80000000u);
  if (sx < 0 || sy < 0 || hb < 0)
    return;
  qg_op(g, "xor", sx, x, hb);
  qg_op(g, "xor", sy, y, hb);
  qg_op(g, "max", sy, sx, sy);
  qg_op2(g, "sub", "", true, -1, sy, sx);
  g->flags_mask = -1;
  qg_consume(g, sx);
  qg_consume(g, sy);
}

// 符号なしの割り算 n / d と余り（*q・*rem に）。商を float の近い値（少しだけ小さめにする）で見積もり、残りで 2 回
// 直し、最後に 1 つ足す。dc は d が定数ならその値（0 は定数でない）。d が 2^31 以上なら商は 0 か 1。d が 0 なら値は決まらない（C でも未定義）
static bool qg_udiv(QGen *g, int n, int d, uint32_t dc, int *q, int *rem) {
  if (n < 0 || d < 0)
    return false;
  int rb;
  if (dc) {
    // 1/d を少し小さめに（1 - 2^-19 を掛け、float に丸めたものが大きければ 1 つ下へ）
    double r = 1.0 / dc * (1.0 - 1.0 / (1 << 19));
    float f = (float)r;
    uint32_t bits;
    memcpy(&bits, &f, 4);
    if ((double)f > r)
      bits--;        // 正の数の 1 つ下の float
    rb = qg_const(g, bits);
  } else {
    int fd = qg_u2f(g, d);
    rb = qg_recip(g, fd);
    qg_consume(g, fd);
    if (rb < 0)
      return false;
    qg_op(g, "fmul", rb, rb, qg_const(g, 0x3f7fffe0u));    // 1 - 2^-19（見積もりを大きくしない）
  }
  // q = n * rb。2^31 以上は ftoi があふれるので、半分にしてから 2 倍
  int fn = qg_u2f(g, n);
  int qq = qg_temp(g), h = qg_temp(g);
  if (fn < 0 || qq < 0 || h < 0)
    return false;
  qg_op(g, "fmul", fn, fn, rb);
  qg_op(g, "ftoi", qq, fn, -1);
  qg_op(g, "fmul", h, fn, QG_IMM + 47);       // 0.5
  qg_op(g, "ftoi", h, h, -1);
  qg_op(g, "shl", h, h, QG_IMM + 1);
  qg_op2(g, "fsub", "", true, -1, fn, qg_const(g, 0x4f000000u));    // N: q < 2^31
  qg_op2(g, "mov", ".ifnn", false, qq, h, -1);
  g->flags_mask = -1;
  qg_consume(g, fn);
  qg_consume(g, h);
  // 残り r = n - q * d（0 以上、d の 2 倍と少しより小さい）。r からもう 1 回見積もる
  int r = qg_temp(g), t = qg_temp(g);
  if (r < 0 || t < 0)
    return false;
  qg_op(g, "mov", t, qq, -1);
  int p = qg_mul32(g, t, d, dc ? dc : -1);
  qg_op(g, "sub", r, n, p);
  qg_consume(g, p);
  int fr = qg_u2f(g, r);
  int q1 = qg_temp(g);
  if (fr < 0 || q1 < 0)
    return false;
  qg_op(g, "fmul", fr, fr, rb);
  qg_op(g, "ftoi", q1, fr, -1);
  qg_consume(g, fr);
  qg_op(g, "add", qq, qq, q1);
  p = qg_mul32(g, q1, d, dc ? dc : -1);
  qg_op(g, "sub", r, r, p);
  qg_consume(g, p);
  // 最後: r >= d なら 1 つ足す
  qg_uge_flags(g, r, d);
  qg_op2(g, "add", ".ifz", false, qq, qq, QG_IMM + 1);
  qg_op2(g, "sub", ".ifz", false, r, r, d);
  if (!dc || dc >= 0x80000000u) {
    // d >= 2^31: 商は n >= d なら 1
    int one = qg_temp(g), nr = qg_temp(g);
    if (one < 0 || nr < 0)
      return false;
    qg_uge_flags(g, n, d);
    qg_op(g, "mov", one, QG_IMM + 0, -1);
    qg_op2(g, "mov", ".ifz", false, one, QG_IMM + 1, -1);
    qg_op(g, "mov", nr, n, -1);
    qg_op2(g, "sub", ".ifz", false, nr, n, d);
    qg_op2(g, "mov", "", true, -1, d, -1);      // N: d の上のビット
    qg_op2(g, "mov", ".ifn", false, qq, one, -1);
    qg_op2(g, "mov", ".ifn", false, r, nr, -1);
    g->flags_mask = -1;
    qg_consume(g, one);
    qg_consume(g, nr);
  }
  if (!dc)
    qg_consume(g, rb);
  *q = qq;
  *rem = r;
  return !g->why;
}

// int・unsigned の / と %（C と同じく 0 の方向へ切り捨て、余りの符号は割られる数と同じ）
static int qg_idiv(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs, int cur) {
  bool uns = ty->is_unsigned, is_div = kind == ND_DIV;
  int64_t c = 0;
  bool cst = is_const_expr(rhs, &c) && (uint32_t)c != 0;
  int a = qg_expr(g, lhs, cur);
  if (a < 0)
    return -1;
  uint32_t uc = (uint32_t)c;
  int k = cst ? qg_log2(uc) : -1;
  if (cst && k >= 0 && (uns || (int32_t)uc > 0)) {
    if (uns)
      return is_div ? qg_binop(g, "shr", a, qg_shamt(g, k)) : qg_binop(g, "and", a, qg_const(g, uc - 1));
    if (k == 0)
      return is_div ? a : (qg_consume(g, a), qg_const(g, 0));
    // 負の数は 2^k - 1 を足してからずらす（0 の方向へ）
    int t = qg_temp(g);
    if (t < 0)
      return -1;
    qg_op(g, "asr", t, a, qg_shamt(g, 31));
    qg_op(g, "shr", t, t, qg_shamt(g, 32 - k));
    qg_op(g, "add", t, a, t);
    if (is_div) {
      qg_consume(g, a);
      qg_op(g, "asr", t, t, qg_shamt(g, k));
      return t;
    }
    qg_op(g, "and", t, t, qg_const(g, (uint32_t)-(int32_t)uc));
    return qg_binop(g, "sub", a, t);
  }
  int q, r;
  if (uns) {
    int d = cst ? qg_const(g, uc) : qg_expr(g, rhs, cur);
    if (!qg_udiv(g, a, d, cst ? uc : 0, &q, &r))
      return -1;
    qg_consume(g, a);
    qg_consume(g, d);
    qg_consume(g, is_div ? r : q);
    return is_div ? q : r;
  }
  // 符号あり: 絶対値で割り、符号を付け直す
  int sa = qg_temp(g), na = qg_temp(g);
  if (sa < 0 || na < 0)
    return -1;
  qg_op(g, "asr", sa, a, qg_shamt(g, 31));
  qg_op(g, "xor", na, a, sa);
  qg_op(g, "sub", na, na, sa);
  qg_consume(g, a);
  int sb = -1, nb;
  uint32_t ub = 0;
  if (cst) {
    ub = (int32_t)uc < 0 ? (uint32_t)-(int64_t)(int32_t)uc : uc;
    nb = qg_const(g, ub);
  } else {
    int b = qg_expr(g, rhs, cur);
    sb = qg_temp(g);
    nb = qg_temp(g);
    if (b < 0 || sb < 0 || nb < 0)
      return -1;
    qg_op(g, "asr", sb, b, qg_shamt(g, 31));
    qg_op(g, "xor", nb, b, sb);
    qg_op(g, "sub", nb, nb, sb);
    qg_consume(g, b);
  }
  if (!qg_udiv(g, na, nb, ub, &q, &r))
    return -1;
  qg_consume(g, na);
  qg_consume(g, nb);
  if (is_div) {
    qg_consume(g, r);
    // 符号: sa ^ sb（b が定数なら、負のときだけ反転）
    int s = qg_temp(g);
    if (s < 0)
      return -1;
    if (sb >= 0)
      qg_op(g, "xor", s, sa, sb);
    else if (cst && (int32_t)uc < 0)
      qg_op(g, "not", s, sa, -1);
    else
      qg_op(g, "mov", s, sa, -1);
    qg_op(g, "xor", q, q, s);
    qg_op(g, "sub", q, q, s);
    qg_consume(g, s);
    qg_consume(g, sa);
    qg_consume(g, sb);
    return q;
  }
  qg_consume(g, q);
  qg_op(g, "xor", r, r, sa);
  qg_op(g, "sub", r, r, sa);
  qg_consume(g, sa);
  qg_consume(g, sb);
  return r;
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
    if (kind == ND_MUL) {
      // 2 * x は x + x（同じ答え。小さな即値の B の枠を使わず、add の側に置ける）
      FPVal fv;
      Node *two = NULL, *x = NULL;
      if (qg_is_f32(lhs->ty) && is_const_fp(lhs, &fv) && fv.chunk32[0] == 0x40000000u)
        two = lhs, x = rhs;
      else if (qg_is_f32(rhs->ty) && is_const_fp(rhs, &fv) && fv.chunk32[0] == 0x40000000u)
        two = rhs, x = lhs;
      if (two && qg_is_f32(x->ty)) {
        int a = qg_expr(g, x, cur);
        return qg_binop(g, "fadd", a, a);
      }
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
    // 2 のべき乗の定数はずらす。ほかは 16 ビットずつに分けて mul24 で（qg_mul32）
    int64_t c;
    Node *x = lhs, *y = rhs;
    bool cst = is_const_expr(rhs, &c) || (is_const_expr(lhs, &c) && (x = rhs, y = lhs));
    if (cst && qg_log2(c & 0xffffffff) >= 0)
      return qg_binop(g, "shl", qg_expr(g, x, cur), qg_shamt(g, qg_log2(c & 0xffffffff)));
    int a = qg_expr(g, x, cur), b = qg_expr(g, y, cur);
    int p = qg_mul32(g, a, b, cst ? (int64_t)(uint32_t)c : -1);
    qg_consume(g, b);
    return p;
  }
  case ND_DIV:
  case ND_REM:
    return qg_idiv(g, kind, ty, lhs, rhs, cur);
  default:
    return qg_fail(g, "this operator (not yet on the GPU)"), -1;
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
    qg_cse_kill(g, lhs->m.var);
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
    const char *why = g->why;
    int j = qg_index(g, lhs->m.lhs, lhs->ty);
    if (j < 0 && !why && g->why && !strcmp(g->why, QG_INDEX_MSG)) {
      g->why = NULL;    // 続いた番地でなければ、1 つずつ DMA で書く
      return qg_scatter(g, lhs->m.lhs, lhs->ty, v, cur);
    }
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
    {
      Node *src = qg_strip_int_casts(n->m.lhs);
      if (!from->is_unsigned && src->kind == ND_VAR && qg_lane(g, src->m.var) >= 0) {
        g->lane_small = true;    // I・X・Y は |値| < 2^24 なら itof で正確（ランタイムが確かめる）
        return qg_unop(g, "itof", qg_expr(g, n->m.lhs, cur));
      }
      return qg_i2f(g, qg_expr(g, n->m.lhs, cur), from->is_unsigned);
    }
    }
    if (qg_is_i32(to) && qg_is_f32(from)) {
      if (to->is_unsigned)
        return qg_f2u(g, qg_expr(g, n->m.lhs, cur));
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
  case ND_MUL: {
    int c = qg_cse_find(g, n);
    if (c < 0)
      return qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
    if (g->cse_valid >> c & 1)
      return g->cse_reg[c];
    int v = qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs, cur);
    if (v < 0)
      return -1;
    if (!qg_retarget(g, v, g->cse_reg[c], "")) {
      qg_op(g, "mov", g->cse_reg[c], v, -1);
      qg_consume(g, v);
    }
    g->cse_valid |= 1u << c;
    return g->cse_reg[c];
  }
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
  unsigned before = g->cse_valid;
  qg_stmts(g, n->ctrl.then, then_m);
  qg_label(g, skip);
  g->cse_valid &= before;      // 飛ばした道と通った道の両方で有効なもの
  qg_forget_arrays(g);
  if (else_m >= 0) {
    qg_newlabel(g, skip, sizeof skip, "else_end");
    qg_skip_if_none(g, else_m, skip);
    before = g->cse_valid;
    qg_stmts(g, n->ctrl.els, else_m);
    qg_label(g, skip);
    g->cse_valid &= before;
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
  unsigned at_head = g->cse_valid;   // 頭で有効な計算（後ろから戻る前に、無効になったものを計算し直す）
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
  for (int c = 0; c < g->ncse && !g->why; c++)
    if ((at_head & ~g->cse_valid) >> c & 1) {
      mark = g->ntemps;
      qg_expr(g, g->csek_node[g->cse_k[c]], loopm);
      qg_release(g, mark);
    }
  qg_flags_of(g, loopm);
  qg_branch(g, ".anynz", head);
  qg_label(g, exit);
  g->cse_valid &= at_head;           // 前で飛んできた道（頭で有効だったもの）と、後ろから落ちてきた道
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
  unsigned red;              // reduction: 変数ごとに 4 ビット（演算 3 ビット | float << 3）| TMU で読む配列 << 16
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
  g->laneoff_reg = qg_alloc(g, 1);
  g->nextoff_reg = qg_alloc(g, 1);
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
  g->pass2 = true;
  g->stored = false;
  for (int j = 0; j < g->narr; j++) {
    g->arr_reg[j] = qg_alloc(g, 0);
    g->arr_val[j] = -1;
    g->arr_ro[j] = !g->arr_written[j];
    g->arr_written[j] = false;
    g->arr_pin[j] = g->arr_ro[j] ? qg_alloc(g, -1) : -1;
  }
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

// ためた sub_reg 個の塊を、ためる配列ごとに 1 回の DMA で書き出す（配列の番地はもう次の塊へ進めてある:
// 始めはそこから 歩幅 × sub_reg 前）
static void qg_flush(QGen *g) {
  char line[64];
  for (int j = 0; j < g->narr; j++)
    if (g->arr_batch[j]) {
      qg_raw(g, "mov -, vw_wait");
      int src[2] = {g->stride_reg, g->sub_reg};
      snprintf(line, sizeof line, "mul24 r1, %s, %s", qg_name(src[0]), qg_name(src[1]));
      qg_line(g, line, QG_ACC + 1, src, 2);
      snprintf(line, sizeof line, "sub r1, %s, r1", qg_name(g->arr_reg[j]));
      qg_line(g, line, QG_ACC + 1, &g->arr_reg[j], 1);
      snprintf(line, sizeof line, "shl r2, %s, -9", qg_name(g->sub_reg));    // << 23（-9 の下の 5 ビット）
      qg_line(g, line, QG_ACC + 2, &g->sub_reg, 1);
      snprintf(line, sizeof line, "or r2, r2, %s", qg_name(g->bdma_reg[j]));
      qg_line(g, line, QG_ACC + 2, &g->bdma_reg[j], 1);
      qg_raw(g, "mov vw_setup, r2");
      qg_raw(g, "mov vw_addr, r1");
    }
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
  g->dummy_reg = -1;
  leave_scope();
  scope = saved;

  int cnt = qg_fixed_regs(g, xtok != NULL);
  int one = xtok ? qg_const(g, 1) : -1;
  for (int k = 0; k < c->red.n; k++)
    if (!g->why && (!strcmp(c->red.op[k], "&&") || !strcmp(c->red.op[k], "||")))
      qg_fail(g, "this reduction (not on the GPU)");

  int body_ops = 0, body_last_w = -1;
  if (!g->why && !getenv("SLIMCC_QPU_NO_CSE")) {
    qg_cse_count(g, node);
    qg_cse_select(g);
  }
  if (!g->why)
    qg_stmts(g, node, QG_ALL);
  if (!g->why) {
    int narr = g->narr, nsc = g->nsc, ncst = g->ncst, nred = g->nred, ngat = g->ngat, nsct = g->nsct;
    cnt = qg_second_pass(g, xtok != NULL);
    one = xtok ? qg_const(g, 1) : -1;
    // 塊の始め: 読むだけの配列の値を受け取り（前の塊か前置きで頼んだもの）、次の塊の分を頼む
    char line[64];
    for (int j = 0; j < g->narr; j++)
      if (g->arr_ro[j]) {
        qg_raw(g, "nop ; ldtmu1");
        snprintf(line, sizeof line, "mov %s, r4", qg_name(g->arr_pin[j]));
        qg_line(g, line, g->arr_pin[j], NULL, 0);
        g->arr_val[j] = g->arr_pin[j];
        g->nmem++;
      }
    for (int j = 0; j < g->narr; j++)
      if (g->arr_ro[j]) {
        int src[2] = {g->arr_reg[j], g->nextoff_reg};
        snprintf(line, sizeof line, "add r1, %s, %s", qg_name(src[0]), qg_name(src[1]));
        qg_line(g, line, QG_ACC + 1, src, 2);
        qg_raw(g, "mov tmu1_s, r1");
      }
    qg_stmts(g, node, QG_ALL);
    if (!g->why && (narr != g->narr || nsc != g->nsc || ncst != g->ncst || nred != g->nred || ngat != g->ngat ||
                    nsct != g->nsct))
      qg_fail(g, "internal error in the GPU code: the second pass differs");
    body_ops = g->nops;
    body_last_w = g->last_w;
  }
  bool wrote = g->nred > 0 || g->nsct > 0;
  for (int j = 0; j < g->narr; j++)
    wrote |= g->arr_written[j];
  if (!g->why && !wrote)
    qg_fail(g, "the loop writes no array");
  if (g->why) {
    res.why = g->why;
    free(g->text.p);
    for (int j = 0; j < g->narr; j++)
      free(g->arr_key[j]);
    for (int i = 0; i < g->ncsek; i++)
      free(g->csek[i]);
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
  for (int k = 0; k < g->nsct; k++)
    qg_unif(g, g->sct_reg[k]);
  if (g->nsct)
    qg_unif(g, g->dummy_reg);
  for (int k = 0; k < g->ncst; k++) {
    snprintf(line, sizeof line, "ldi %s, 0x%x", qg_name(g->cst_reg[k]), g->cst[k]);
    qg_line(g, line, g->cst_reg[k], NULL, 0);
  }
  for (int r = 0; r < g->nred; r++) {
    snprintf(line, sizeof line, "ldi %s, 0x%x", qg_name(g->red_home[r]),
             qg_red_identity(g->red_op[r], g->red_float[r]));
    qg_line(g, line, g->red_home[r], NULL, 0);
  }
  // VPM と DMA の設定（docs/qpu.md、samples/qpu_vec.c と同じ。読み込みは qpu_num 行目）
  qg_raw(g, "mov r1, qpu_num");
  qg_raw(g, "ldi r2, 0x81011000");
  qg_raw(g, "shl r3, r1, 4");
  snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->setup_dmald));
  qg_line(g, line, g->setup_dmald, NULL, 0);
  qg_raw(g, "ldi r2, 0x101a00");
  snprintf(line, sizeof line, "or %s, r2, r1", qg_name(g->setup_vpmrd));
  qg_line(g, line, g->setup_vpmrd, NULL, 0);
  // 書き出しは VPM の 12 + qpu_num * 4 行目から 4 行（読み込みの行と分け、書き出しの DMA の間も読み込める）。
  // ためない書き出しは最後の行、ためる配列は batch 行ずつ
  qg_raw(g, "shl r1, r1, 2");
  qg_raw(g, "add r1, r1, 12");
  qg_raw(g, "add r3, r1, 3");
  qg_raw(g, "ldi r2, 0x1a00");
  snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->setup_vpmwr));
  qg_line(g, line, g->setup_vpmwr, NULL, 0);
  qg_raw(g, "ldi r2, 0x80904000");
  qg_raw(g, "shl r3, r3, 7");
  snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->setup_dmast));
  qg_line(g, line, g->setup_dmast, NULL, 0);
  if (g->nsct) {
    // 1 語の DMA（UNITS 1、DEPTH 1、横）: ためない書き出しの行の要素 X（X は要素ごとに足す）
    qg_raw(g, "ldi r2, 0x80814000");
    snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->sct_setup_reg));
    qg_line(g, line, g->sct_setup_reg, NULL, 0);
  }
  for (int j = 0, off = 0; j < g->narr; j++)
    if (g->arr_batch[j]) {
      snprintf(line, sizeof line, "add r3, r1, %d", off);
      qg_raw(g, line);
      off += g->batch;
      qg_raw(g, "ldi r2, 0x1a00");
      snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->bvpm_reg[j]));
      qg_line(g, line, g->bvpm_reg[j], NULL, 0);
      qg_raw(g, "ldi r2, 0x80104000");      // 行の数（UNITS）は書き出すときに足す
      qg_raw(g, "shl r3, r3, 7");
      snprintf(line, sizeof line, "or %s, r2, r3", qg_name(g->bdma_reg[j]));
      qg_line(g, line, g->bdma_reg[j], NULL, 0);
    }
  if (g->batch) {
    // DMA の行と行の間（メモリの上）: この QPU の次の塊までの距離 - 64 バイト
    qg_raw(g, "ldi r2, 64");
    snprintf(line, sizeof line, "sub r3, %s, r2", qg_name(g->stride_reg));
    qg_line(g, line, QG_ACC + 3, &g->stride_reg, 1);
    qg_raw(g, "ldi r2, 0xc0000000");
    qg_raw(g, "or r3, r3, r2");
    qg_raw(g, "mov vw_setup, r3");
    snprintf(line, sizeof line, "mov %s, 0", qg_name(g->sub_reg));
    qg_line(g, line, g->sub_reg, NULL, 0);
  }
  // 読むだけの配列: 最初の塊の分を頼む（TMU1。ばらばらの番地の読み出しは TMU0）
  qg_raw(g, "mov r1, elem_num");
  qg_raw(g, "shl r1, r1, 2");
  snprintf(line, sizeof line, "mov %s, r1", qg_name(g->laneoff_reg));
  qg_line(g, line, g->laneoff_reg, NULL, 0);
  snprintf(line, sizeof line, "add %s, r1, %s", qg_name(g->nextoff_reg), qg_name(g->stride_reg));
  qg_line(g, line, g->nextoff_reg, &g->stride_reg, 1);
  qg_raw(g, "nop");
  for (int j = 0; j < g->narr; j++)
    if (g->arr_ro[j]) {
      int src[2] = {g->arr_reg[j], g->laneoff_reg};
      snprintf(line, sizeof line, "add r1, %s, %s", qg_name(src[0]), qg_name(src[1]));
      qg_line(g, line, QG_ACC + 1, src, 2);
      qg_raw(g, "mov tmu1_s, r1");
    }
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
  if (xtok)
    qg_normalize(g, 1, one);
  snprintf(line, sizeof line, "sub.setf %s, %s, 1", qg_name(cnt), qg_name(cnt));
  qg_line(g, line, cnt, &cnt, 1);
  qg_branch(g, ".anynz", "loop");
  // ためた残りを書き出す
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

  uint32_t *words;
  char err[160];
  int n = -1;
  if (!getenv("SLIMCC_QPU_NO_SCHED")) {
    char *rf = getenv("SLIMCC_QPU_NO_REGFILE") ? NULL : qg_regfiles(s.p);
    char *sc = qg_schedule(rf ? rf : s.p);
    free(rf);
    char *fd = sc && !getenv("SLIMCC_QPU_NO_DELAY") ? qg_fill_delay(sc) : NULL;
    if (fd) {
      free(sc);
      sc = fd;
    }
    if (sc && (n = qpu_asm(sc, &words, err, sizeof err)) >= 0) {
      free(s.p);
      s.p = sc;
    } else {
      if (getenv("SLIMCC_QPU_DUMP"))
        fprintf(stderr, "---- QPU: the reordered code did not assemble (%s)\n%s", err, sc ? sc : "");
      free(sc);
    }
  }
  if (getenv("SLIMCC_QPU_DUMP"))
    fprintf(stderr, "---- QPU (%s:%d)\n%s----\n", vtok->file->name, vtok->line_no, s.p);
  if (n < 0)
    n = qpu_asm(s.p, &words, err, sizeof err);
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
      if (g->arr_ro[j])
        res.red |= 1u << (16 + j);     // TMU で読む（書く配列と重なれば CPU で: ランタイムが調べる）
    }
    for (int k = 0; k < g->nsc; k++)
      omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->sc_tok[k]->len, g->sc_tok[k]->loc);
    for (int r = 0; r < g->nred; r++) {
      res.red |= (unsigned)(g->red_op[r] | g->red_float[r] << 3) << (4 * r);
      omp_addf(&a, "%s(void *)&(%.*s)", na++ ? ", " : "", g->red_tok[r]->len, g->red_tok[r]->loc);
    }
    if (g->lane_small)
      res.red |= 1u << 24;
    for (int k = 0; k < g->ngat; k++)
      omp_addf(&a, "%s%s", na++ ? ", " : "", g->gat_args[k]);
    for (int k = 0; k < g->nsct; k++)
      omp_addf(&a, "%s%s", na++ ? ", " : "", g->sct_args[k]);
    res.args = a.p ? a.p : calloc(1, 8);
    if (!a.p)
      strcpy(res.args, "0");
    int ops = g->has_loop ? 1023 : (body_ops < 1023 ? body_ops : 1023);
    res.shape |= (unsigned)ops << 8 | (unsigned)(g->nmem < 255 ? g->nmem : 255) << 18 | (unsigned)g->ngat << 26 | (unsigned)g->nsct << 30;
  }
  free(s.p);
  for (int j = 0; j < g->narr; j++)
    free(g->arr_key[j]);
  for (int k = 0; k < g->ngat; k++)
    free(g->gat_args[k]);
  for (int k = 0; k < g->nsct; k++)
    free(g->sct_args[k]);
  for (int i = 0; i < g->ncsek; i++)
    free(g->csek[i]);
  free(g);
  return res;
}
