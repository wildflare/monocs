// ループのベクトル化（ir_vec*.c）の中だけの宣言
//
// ir_vec.c       流れ: 数えるループを見分け、計画を立て（ir_vec_plan）、ベクトルのループを今のループの前に置く
// ir_vec_check.c 配列の重なりなどを、実行のときに確かめる命令
// ir_vec_plan.c  本体の文を調べて計画（VecPlan）にする。扱えなければ false（まだ何も出していない）
// ir_vec_expr.c  式を計算の節（VecNode）にする。レーンの幅を選ぶ
// ir_vec_range.c 整数の式の値の範囲
// ir_vec_nest.c  外側のループのベクトル化: 本体に数えるループを 1 つ含む形（行列の掛け算の j、畳み込み）
// ir_vec_addr.c  番地をループの変数の 1 次式（VecLin）にする
#pragma once

#include "ir_int.h"

#define VEC_BYTES 16      // 1 つのベクトル
#define VEC_MAX_VEC 4     // 1 つの節が、1 回に使うベクトルの数（要素の数 × レーンの幅 ÷ 16）
#define VEC_ACC 2         // まとめる変数 1 つに使うベクトルの数
#define VEC_MAX_TERMS 8
#define VEC_MAX_NODES 96
#define VEC_MAX_REFS 16
#define VEC_MAX_GROUPS 6
#define VEC_MAX_WRITTEN 16
#define VEC_MAX_STMTS 16

// 番地 = c * V + k + Σ 項 * m。項は、変わらない整数・ポインタの変数の値（var）、配列などの変数の番地（var で is_addr）、
// 変わらない式（node）
typedef struct {
  Obj *var;
  bool is_addr;
  Node *node;
  int64_t m;
} VecTerm;

typedef struct {
  int64_t c, k;
  VecTerm t[VEC_MAX_TERMS];
  int n;
} VecLin;

typedef enum { VC_NONE, VC_INT, VC_F32, VC_F64 } VecClass;   // VC_INT は 1・2・4 バイトの整数

typedef struct {
  int64_t lo, hi;
} VecRange;

typedef enum { VN_LOAD, VN_INV, VN_OP, VN_IV, VN_ZERO, VN_UNI, VN_LV } VecNodeKind;
// VN_UNI: 内側のループの中で、どのレーンも同じ値の式（inv）。VN_LV: 内側のループをまたぐ変数の値（ref が VecPlan の lv の番号）   // VN_IV: V の値（32 ビット）

#define VEC_MAX_REDS 4
#define VEC_MAX_INVLOADS 8
#define VEC_MAX_LV 4

// 計算の節（番号の順に計算する）
typedef struct {
  VecNodeKind kind;
  VecClass cls;
  int w;            // レーンの幅（バイト）
  int op;           // VN_OP: VO_*
  int sh;           // ずらす量
  int a, b, c;      // 入力の節（-1 はなし）
  int ref;          // VN_LOAD
  Node *inv;        // VN_INV: ループの中で変わらない式
  int uses;
  int pair;         // 隣どうしを足した回数（要素の数が 2^pair 分の 1）
} VecNode;

// 計算した値（整数なら、レーンが r の範囲の値そのものを表す）
typedef struct {
  int node;
  VecRange r;
} VecVal;

// 読み書き（本体に出てくる順）
typedef struct {
  Node *lv;         // 左辺値
  bool store;
  Type *ty;         // 要素の型
  int group;        // 番地の差が定数だとわかっている仲間
  int64_t off;      // 仲間の最初のものからの位置
  bool cond;        // 条件が成り立つときだけの読み出し（同じ場所を必ず読み書きするものがほかになければ、先に読めない）
} VecRef;

// 1 回に進む量が要素の m 倍（2〜4）の仲間（RGB の画素など）は、どれも同じ m 個の並びの中にあるものだけを扱い、
// ld2〜ld4 で順ごとに分けて読む。書くのは m 個すべてに書くときだけ（st2〜st4。最後の書き込みの所でまとめて）
typedef struct {
  VecLin lin;       // 最初のものの番地
  Node *lv;
  int m;            // 1 回に進む要素の数（1 なら続いた番地）
  int size;         // 要素の大きさ
  int64_t lo;       // m > 1: 並びの頭（仲間の最初のものからの位置）
  int nstore;       // m > 1: 書き込みの数
  bool inner;       // 番地が内側のループの変数で変わる（読み出しだけ。番地はその場で計算する）
} VecGroup;

// 1 回ごとにまとめていく変数（合計・最大・最小。整数だけ: 足す順番が変わっても答えが同じ）
typedef struct {
  Obj *var;
  int op;           // VO_ADD か VO_SMAX など
  int w;            // レーンの幅（合計は 4）
  bool cmp_signed;  // 最大・最小: 変数と比べる型が符号つきか
} VecRed;

typedef enum { VS_CALC, VS_SETLV, VS_BEGIN, VS_END } VecStepKind;

// 出す順: 節の計算（ref も red も -1）、書き込み、まとめ。VS_SETLV は lv[ref] に node を入れる、VS_BEGIN・VS_END は内側のループ
typedef struct {
  VecStepKind kind;
  int node;         // 計算する節・書く値
  int ref;          // 書き込み先（なければ -1）
  int red;          // まとめる先（なければ -1）
  bool sub;         // 足す代わりに引く
} VecStep;

// 数えるループの条件 V < E・V <= E（E > V・E >= V も）
typedef struct {
  Node *bound;      // E（比べる型に変換したもの）
  bool incl;        // <=
  bool wide;        // 64 ビットで比べる（E - V があふれうるので、先に条件そのものを調べる）
} VecCond;

typedef struct {
  Obj *var;         // ループの変数 V
  int64_t step;     // V が 1 回に増える数
  int block;        // 1 回に進む要素の数
  int tail;         // スカラーのループに残す回数（並びの終わりに読まない要素があれば 1: 配列の外を読まないように）
  Obj *written[VEC_MAX_WRITTEN];  // 本体で書き換える変数
  int nwritten;
  struct {
    Obj *var;
    VecVal v;
  } tmp[VEC_MAX_WRITTEN];         // 本体の中で先に代入してから使う変数と、今の値
  int ntmp;
  VecNode nodes[VEC_MAX_NODES];
  int nnodes;
  VecRef refs[VEC_MAX_REFS];
  int nrefs;
  VecGroup groups[VEC_MAX_GROUPS];
  int ngroups;
  VecStep steps[VEC_MAX_NODES + VEC_MAX_STMTS];
  int nsteps;
  VecRed reds[VEC_MAX_REDS];
  int nreds;
  bool uses_iv;     // VN_IV がある
  Node *invload[VEC_MAX_INVLOADS];  // ループの中で変わらないとみなす読み出し（m->n など。書き込みと重ならないかを先に調べる）
  int ninvload;
  // 外側のループのベクトル化（ir_vec_nest.c）: 本体の中の数えるループ 1 つ
  Node *outer, *inner;
  Obj *k;           // その変数 K
  bool kfree;       // 内側の本体を調べている間: K は変わらないものとして扱う
  VecCond kcond;
  Node *uniload[VEC_MAX_INVLOADS];  // 番地が K で変わり V では変わらない読み出し（a[i][k] など）
  int nuniload;
  struct {
    Obj *var;
    int w;
  } lv[VEC_MAX_LV];                 // 内側のループをまたぐ変数
  int nlv;
  int mask;         // if の中: 成り立つ要素が全部 1 の節（-1 はいつも）
  int incond;       // ?: の腕・&& の右など、いつも計算するとは限らない所の深さ
  VecVal cur;       // ND_NULL_EXPR（複合代入の左辺の今の値）
} VecPlan;

// ir_vec_addr.c
bool ir_vec_invariant(VecPlan *P, Node *e, int depth);
bool ir_vec_lin_addr(VecPlan *P, Node *lv, VecLin *l);
bool ir_vec_same_expr(Node *x, Node *y);
bool ir_vec_same_terms(const VecLin *x, const VecLin *y);
bool ir_vec_distinct(const VecLin *x, const VecLin *y);

// ir_vec_range.c
VecClass ir_vec_class(Type *ty);
VecRange ir_vec_type_range(Type *ty);
bool ir_vec_within(VecRange a, VecRange b);
bool ir_vec_fits_u(VecRange r, int w);
bool ir_vec_fits_s(VecRange r, int w);
bool ir_vec_const_node(Node *n, int64_t *v);
int ir_vec_find_tmp(VecPlan *P, Obj *var);
VecRange ir_vec_range(VecPlan *P, Node *e, int depth);

// ir_vec_expr.c
int ir_vec_op(VecPlan *P, VecClass cls, int w, int op, int a, int b, int c);
int ir_vec_leaf(VecPlan *P, VecNodeKind kind, VecClass cls, int w);
int ir_vec_conv(VecPlan *P, int v, int w, bool sign);
int ir_vec_new_ref(VecPlan *P, Node *lv, bool store);
Node *ir_vec_strip_int(Node *n);
bool ir_vec_minmax(Node *cond, Node *t, Node *f, bool *max, Node **l, Node **r);
int ir_vec_exact(VecRange r, int w, bool type_signed, bool *sign);
int ir_vec_mask(VecPlan *P, Node *c, int depth);
int ir_vec_bsl(VecPlan *P, VecClass cls, int w, int m, int a, int b);
int ir_vec_use(VecPlan *P, VecVal v, int w);
int ir_vec_int(VecPlan *P, Node *e, int w, int depth);
int ir_vec_fp(VecPlan *P, Node *e, int depth);

// ir_vec_nest.c
bool ir_vec_uses_k(VecPlan *P, Node *e);
bool ir_vec_affine(VecPlan *P, Node *e, int depth);
bool ir_vec_inner_loop(VecPlan *P, Node *s);
bool ir_vec_nest_static_ok(VecPlan *P);
void ir_vec_check_trips(VecPlan *P, IrBlock *no);
void ir_vec_check_nest(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no);

// ir_report.c: ベクトル化できなかった段階（理由は、式をたどり直して探す）
typedef enum { VF_FORM, VF_PLAN, VF_COND, VF_OVERLAP, VF_FEW } VecFail;
void ir_report_novec(Node *node, VecPlan *P, VecFail fail);

// ir_vec.c
bool ir_vec_cond(VecPlan *P, Node *cond, VecCond *c);
IrInst *ir_vec_offset(IrInst *p, int64_t off);

// ir_vec_check.c
void ir_vec_extent(VecPlan *P, int g, int64_t *lo, int64_t *hi, bool *store);
bool ir_vec_static_ok(VecPlan *P);
void ir_vec_check_overlap(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no);
void ir_vec_check_invloads(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no);

// ir_vec_plan.c
bool ir_vec_find_written(VecPlan *P, Node *n, int depth);
bool ir_vec_stmt(VecPlan *P, Node *s);
Node *ir_vec_strip_void(Node *e);
bool ir_vec_plan(VecPlan *P, Node *body);
