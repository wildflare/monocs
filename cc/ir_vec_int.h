// ループのベクトル化（ir_vec*.c）の中だけの宣言
//
// ir_vec.c       流れ: 数えるループを見分け、計画を立て（ir_vec_plan）、ベクトルのループを今のループの前に置く
// ir_vec_plan.c  本体の文を調べて計画（VecPlan）にする。扱えなければ false（まだ何も出していない）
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

typedef enum { VN_LOAD, VN_INV, VN_OP, VN_IV } VecNodeKind;   // VN_IV: V の値（32 ビット）

#define VEC_MAX_REDS 4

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
} VecRef;

typedef struct {
  VecLin lin;       // 最初のものの番地
  Node *lv;
} VecGroup;

// 1 回ごとにまとめていく変数（合計・最大・最小。整数だけ: 足す順番が変わっても答えが同じ）
typedef struct {
  Obj *var;
  int op;           // VO_ADD か VO_SMAX など
  int w;            // レーンの幅（合計は 4）
  bool cmp_signed;  // 最大・最小: 変数と比べる型が符号つきか
} VecRed;

// 出す順: 節の計算（ref も red も -1）、書き込み、まとめ
typedef struct {
  int node;         // 計算する節・書く値
  int ref;          // 書き込み先（なければ -1）
  int red;          // まとめる先（なければ -1）
  bool sub;         // 足す代わりに引く
} VecStep;

typedef struct {
  Obj *var;         // ループの変数 V（1 ずつ増える）
  int block;        // 1 回に進む要素の数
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
  VecVal cur;       // ND_NULL_EXPR（複合代入の左辺の今の値）
} VecPlan;

// ir_vec_addr.c
bool ir_vec_invariant(VecPlan *P, Node *e, int depth);
bool ir_vec_lin_addr(VecPlan *P, Node *lv, VecLin *l);
bool ir_vec_same_expr(Node *x, Node *y);
bool ir_vec_same_terms(const VecLin *x, const VecLin *y);
bool ir_vec_distinct(const VecLin *x, const VecLin *y);

// ir_vec_plan.c
VecClass ir_vec_class(Type *ty);
bool ir_vec_plan(VecPlan *P, Node *body);
