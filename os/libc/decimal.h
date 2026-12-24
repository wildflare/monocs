// 正確な 10 進の桁の並び（decimal.c）。ldtoa.c（浮動小数点 → 10 進）と strtold.c（10 進 → 浮動小数点）が使う

#pragma once
#include <stdbool.h>
#include <stdint.h>

// Linux で glibc と比べるとき（tools/picolibc/test_ldtoa.c）は、名前を変えてコンパイルする
#ifdef LDTOA_TEST
#define ENGINE(name) test_##name
#else
#define ENGINE(name) name
#endif

//
// 10 進の桁の並び: 値 = 0.d[0]d[1]...d[nd-1] × 10^dp
// binary128 の値は最大で約 16,500 桁（2^-16494 の 10 進展開）なので、それより大きく取り、正確に持つ
//

#define MAX_DIGITS 17200 // 左へずらすときの余裕（20 桁）を含む

typedef struct {
  uint8_t d[MAX_DIGITS];
  int nd;
  int dp;
  bool trunc; // 桁が入りきらず、0 でない桁を捨てた（ここでは起きない大きさにしている）
} Decimal;

// コアごとに持つ（複数のコアから同時に strtod・printf を呼べるように）
extern _Thread_local Decimal dec;

void dec_trim(void);                       // 後ろの 0 を除く
void dec_set(uint64_t hi, uint64_t lo);    // 128 ビットの整数を入れる
void dec_shift(int k);                     // 2^k を掛ける（負なら割る）
bool dec_round_up(int nd);                 // nd 桁に丸めるとき、切り上げるか（偶数への丸め）
void dec_round(int nd);                    // 先頭から nd 桁に丸める

// binary128 のビット列
typedef union {
  long double f;
  struct {
    uint64_t lo, hi;
  } w;
} F128;
