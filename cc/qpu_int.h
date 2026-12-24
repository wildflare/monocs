// OpenMP の target のループを GPU の機械語にする（qpu_*.c）の中だけの宣言
//
//   qpu_compile.c  ループ全体（2 回の生成、受け持ちの分け方）
//   qpu_frame.c    本体の前と後ろ（始めの設定、次の塊へ、終わりの書き出し）
//   qpu_core.c     命令の行、レジスタの割り当て、定数
//   qpu_mem.c      配列の読み書き（DMA・TMU・ばらばらの番地）
//   qpu_var.c      変数の置き場所
//   qpu_cse.c      同じ計算を 2 回しない
//   qpu_arith.c    float の割り算・平方根、int の掛け算・割り算、変換
//   qpu_expr.c     式と条件
//   qpu_stmt.c     文
//   qpu_sched.c    命令の並べ替えと組み合わせ
//   qpu_delay.c    分岐の遅延を埋める
//   qpu_regfile.c  regfile の A・B を付け直す
//
// ---- #pragma omp target のループを GPU（VideoCore IV の QPU）の機械語にする（2026-12-04。段階 2〜5 と続き）----
// ループの本体を木に読み、次の形だけなら QPU のアセンブリを作り、コンパイルの時点で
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
#pragma once

#include "omp_int.h"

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

#define QG_INDEX_MSG "the GPU reads and writes only P[i + c] (with collapse(2), P[y * W + x + c])"

typedef struct {
  char text[96];
  int kind;           // 0 並べ替える演算、1 nop、2 そのまま（区切り）、3 ラベル
  int side;           // 1 add、2 mul、3 どちらも（mov）
  char dst[8];
  char src[3][8];
  int nsrc;
  bool cond, setf;
} QsLine;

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

// qpu_core.c
const char *qg_name(int r);
int qg_alloc_own(QGen *g, int file, int own);
int qg_temp(QGen *g);
void qg_line(QGen *g, const char *line, int dst, const int *src, int nsrc);
void qg_op2(QGen *g, const char *op, const char *cond, bool setf, int dst, int a, int b);
bool qg_retarget(QGen *g, int v, int home, const char *cond);
int qg_const(QGen *g, uint32_t bits);
bool qg_is_body_local(QGen *g, Obj *var);
int qg_red_index(QGen *g, Node *n);
bool qg_is_priv(QGen *g, Node *n);
bool qg_same(Node *a, Node *b);

// qpu_mem.c
int qg_index(QGen *g, Node *addr, Type *elem);
void qg_forget_arrays(QGen *g);
int qg_load(QGen *g, int j);
int qg_gather(QGen *g, Node *addr, Type *elem, int cur);
int qg_scatter(QGen *g, Node *addr, Type *elem, int v, int cur);
void qg_store(QGen *g, int j, int v, int cur);
int qg_f64_as_f32(QGen *g, Node *n, int cur);
void qg_flush(QGen *g);

// qpu_var.c
int qg_binop(QGen *g, const char *op, int a, int b);
int qg_unop(QGen *g, const char *op, int a);
int qg_home(QGen *g, Obj *v);
int qg_red_var(QGen *g, Node *n, int k);
uint32_t qg_red_identity(int code, bool f);
int qg_var(QGen *g, Node *n);

// qpu_cse.c
void qg_cse_count(QGen *g, Node *n);
void qg_cse_select(QGen *g);
int qg_cse_find(QGen *g, Node *n);

// qpu_arith.c
int qg_sqrt(QGen *g, int x);
int qg_i2f(QGen *g, int x, bool uns);
int qg_f2u(QGen *g, int f);
int qg_arith(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs, int cur);

// qpu_sched.c
void qs_parse(QsLine *l, const char *s, size_t n);
char *qg_schedule(const char *src);

// qpu_delay.c
char *qg_fill_delay(const char *src);

// qpu_regfile.c
char *qg_regfiles(const char *src);

// qpu_expr.c
bool qg_clear_false(QGen *g, int mask, Node *cond, int cur);
int qg_expr(QGen *g, Node *n, int cur);

// qpu_stmt.c
void qg_branch(QGen *g, const char *cond, const char *label);
bool qg_stmts(QGen *g, Node *n, int cur);

// qpu_frame.c
void qg_receive(QGen *g);
void qg_prologue(QGen *g, int cnt, int one);
void qg_epilogue(QGen *g, int cnt, int one);

// qpu_compile.c
QpuLoop qg_compile(Token *body, Token *end, Token *vtok, Token *xtok, const char *wtext, OmpClauses *c);

static inline QPred qg_pnot(QPred p) {
  return (QPred)(p ^ 1);
}

static inline bool qg_fail(QGen *g, const char *why) {
  if (!g->why)
    g->why = why;
  return false;
}

static inline int qg_alloc(QGen *g, int file) {
  return qg_alloc_own(g, file, OWN_FIXED);
}

static inline void qg_free(QGen *g, int r) {
  if (r >= 0 && r < QG_ACC + 4 && r != QG_ACC)
    g->owner[r] = OWN_FREE;
}

// 式の子の値を使い終わった: 一時の値（アキュムレーター・regfile）は、すぐ返す（長い式でレジスタが足りなくならない
// ように）。変数・定数・読んだ配列の値などは返さない
static inline void qg_consume(QGen *g, int r) {
  if (r >= 0 && r < QG_ACC + 4 && r != QG_ACC && g->owner[r] == OWN_TEMP)
    g->owner[r] = OWN_FREE;
}

// 文の終わり: その文で取った一時のレジスタを返す（読んだ配列の値として残したものを除く）
static inline void qg_release(QGen *g, int mark) {
  for (int k = mark; k < g->ntemps; k++)
    if (g->owner[g->temps[k]] == OWN_TEMP)
      g->owner[g->temps[k]] = OWN_FREE;
  g->ntemps = mark;
}

static inline bool qg_is_rf(int r) {
  return r >= 0 && r < QG_ACC;
}

static inline void qg_raw(QGen *g, const char *line) {
  qg_line(g, line, -1, NULL, 0);
}

static inline void qg_label(QGen *g, const char *name) {
  omp_addf(&g->text, "%s:\n", name);
  g->flags_mask = -1;
}

static inline void qg_op(QGen *g, const char *op, int dst, int a, int b) {
  qg_op2(g, op, "", false, dst, a, b);
}

// フラグを「mask が 0 の要素で Z」にする（同じならそのまま）
static inline void qg_flags_of(QGen *g, int mask) {
  if (g->flags_mask == mask)
    return;
  qg_op2(g, "mov", "", true, -1, mask, -1);
  g->flags_mask = mask;
}

static inline bool qg_is_f32(Type *ty) {
  return ty->kind == TY_FLOAT;
}

static inline bool qg_is_i32(Type *ty) {
  return is_integer(ty) && ty->kind != TY_BOOL && ty->size == 4 && ty->kind != TY_BITINT;
}

static inline int qg_lane(QGen *g, Obj *v) {
  for (int d = 0; d < g->dims; d++)
    if (g->lane[d] == v)
      return d;
  return -1;
}

static inline Node *qg_strip_int_casts(Node *n) {
  add_type(n);
  while (n->kind == ND_CAST && is_integer(n->ty) && is_integer(n->m.lhs->ty) && n->ty->size >= 4 &&
         n->m.lhs->ty->size >= 4)
    n = n->m.lhs;
  return n;
}

// 変数 v を書き換えた: v を使う計算は計算し直す
static inline void qg_cse_kill(QGen *g, Obj *v) {
  for (int c = 0; c < g->ncse; c++)
    for (int i = 0; i < g->cse_ndep[c]; i++)
      if (g->cse_dep[c][i] == v)
        g->cse_valid &= ~(1u << c);
}

static inline bool qs_alnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// ばらばらの番地への書き込み P[添字] = v。QPU の DMA は番地を要素 0 からしか取らないので、16 の要素ごとに番地の
// ベクトルを回して（rot）その要素を要素 0 にし、VPM の行のその要素 1 語を DMA で書く。動いていない要素は捨てる場所へ
static inline void qg_newlabel(QGen *g, char *buf, size_t n, const char *what) {
  snprintf(buf, n, "%s%d", what, ++g->nlabel);
}

static inline void qg_unif(QGen *g, int r) {
  char line[64];
  snprintf(line, sizeof line, "mov %s, unif", r < 0 ? "-" : qg_name(r));
  qg_line(g, line, r, NULL, 0);
}
