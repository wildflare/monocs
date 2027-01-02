// 命令の並べ替え（sched_*.c）の中だけの宣言: 命令の表の形
//
//   sched_table.c  命令の表（種類・遅れ）
//   sched_ops.c    1 行のアセンブリを読み解く
//   sched_model.c  Cortex-A53 の模型と、並べ替え
#pragma once

#include "../ir_int.h"

typedef struct {
  uint64_t w[2];
} SchSet;

static inline bool sch_has(const SchSet *s, int r) {
  return (s->w[r >> 6] >> (r & 63)) & 1;
}

static inline bool sch_meets(const SchSet *a, const SchSet *b) {
  return (a->w[0] & b->w[0]) || (a->w[1] & b->w[1]);
}

enum {
  SP_ALU, SP_LS, SP_MUL, SP_DIV, SP_FP, SP_FMA, SP_FDIV,
};

typedef struct {
  const char *text;
  int len;
  const IrRec *rec;         // この行の記録（ir_*.c。かけらを作るとき sch_put_rec が集める）
  SchSet defs, uses;
  SchSet early, late, acc;  // 受け取る側の読む時期（+1、-1、-4）
  int8_t lat;               // 結果ができるまで
  int8_t pipe;
  int8_t occ;               // そのユニットを使うサイクル数
  int8_t mem;               // 0、1 ロード、2 ストア
  bool fixed;               // 区切り（動かさない）
  bool known;               // 番地が「土台 + 即値」でわかる
  int8_t base;
  int16_t basever;          // 土台を最後に書いた命令（-1: この並びの前）
  int64_t off;
  int size;
} SchIns;

// 命令の種類
enum {
  SC_ALU,     // 書く先 + 読む
  SC_ALUSH,   // ずらす・取り出す（即値の形なら入力が早く要る）
  SC_MOVK,    // 書く先も読む
  SC_BFI,     // 書く先も読む・入力が早く要る
  SC_CMP,     // 書く先なし、フラグを書く
  SC_MUL,
  SC_MULH,
  SC_DIV,
  SC_LOAD,
  SC_STORE,
  SC_FP,
  SC_FMOV,
  SC_FMA,
  SC_FDIV,
  SC_SCVTF,
  SC_FCVTZ,
  SC_VMLA,    // ベクトルの積和（書く先が足す側）
  SC_VEC,     // ベクトルだけの命令
  SC_TERM,    // 分岐・呼び出し（区切り）
};
enum {
  SF_DEFF = 1,  // フラグを書く
  SF_USEF = 2,  // フラグを読む
  SF_PAIR = 4,  // 2 つのレジスタ（ldp・stp）
};
typedef struct {
  const char *name;
  int8_t cls;
  int8_t size;   // ロード・ストアの大きさ（0: レジスタで決まる）
  int8_t flags;
  int8_t lat;
} SchOp;

// 名前（長さ n）の命令。表になければ NULL
const SchOp *sch_lookup(const char *s, int n);

// sched_ops.c
int sch_ctz(uint64_t m);
void sch_parse(SchIns *in, const char *line, int len);
