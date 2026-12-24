// 浮動小数点 → 10 進（printf）: picolibc の __ldtoa_engine・__dtoa_engine の代わり。逆向き（strtold など）は strtold.c
//
// picolibc の実装は long double の中で 10 のべき乗を掛けて近似するので、printf の %Le・%Lg・%Lf の
// 最後の桁や strtold の最後のビットが正しくない。ここでは値を 10 進の桁の並びで正確に持ち（decimal.c）、
// 偶数への丸め（最近接）で正しく丸める。
// カーネルのオブジェクトとして libc.a より先にリンクされるので、picolibc の同名の関数は使われない。
//
// 引数と戻り値の約束は picolibc の libc/stdio/dtoa.h と ldtoa_engine.c、atold_engine.c に合わせる
// （struct dtoa の形、桁数の上限 LDTOA_MAX_DIG = 34、%f のときの桁数の決め方）。
// 確認: tools/picolibc/test_ldtoa.c（Linux の glibc と比べる）

#include "decimal.h"

// picolibc の libc/stdio/dtoa.h と同じ
#define DTOA_MINUS 1
#define DTOA_ZERO 2
#define DTOA_INF 4
#define DTOA_NAN 8
#define LDTOA_MAX_DIG 34

struct dtoa {
  int32_t exp;
  uint8_t flags;
  char digits[LDTOA_MAX_DIG];
};

// 仮数部（整数 hi:lo）× 2^e2 を 10 進にして、dtoa に入れる（printf が使う形。picolibc の約束どおり）
static int to_decimal(uint64_t hi, uint64_t lo, int e2, struct dtoa *dtoa, int max_digits,
                      bool fmode, int max_decimals) {
  if (max_digits > LDTOA_MAX_DIG)
    max_digits = LDTOA_MAX_DIG;
  dec_set(hi, lo);
  dec_shift(e2);

  int decexp = dec.dp - 1; // 先頭の桁の 10 進の指数
  int nd = max_digits;
  if (fmode) {
    // 小数点以下 max_decimals 桁までを出す（10^-max_decimals の位で丸める）
    nd = max_decimals + decexp + 1;
    if (nd > max_digits)
      nd = max_digits;
  }
  dec_round(nd);
  if (dec.nd == 0) {
    // 丸めて 0 になった（%f で、表示する桁より小さい）
    dtoa->digits[0] = '0';
    dtoa->exp = -max_decimals;
    return 1;
  }
  decexp = dec.dp - 1;
  int n = max_digits;
  if (fmode) {
    n = max_decimals + decexp + 1;
    if (n > max_digits)
      n = max_digits;
    if (n < 1)
      n = 1;
  }
  for (int i = 0; i < n; i++)
    dtoa->digits[i] = '0' + (i < dec.nd ? dec.d[i] : 0);
  dtoa->exp = decexp;
  return n;
}

int ENGINE(__ldtoa_engine)(long double x, struct dtoa *dtoa, int max_digits, bool fmode,
                           int max_decimals) {
  F128 v = {.f = x};
  dtoa->flags = 0;
  if (v.w.hi >> 63)
    dtoa->flags |= DTOA_MINUS;
  int e = (v.w.hi >> 48) & 0x7FFF;
  uint64_t fhi = v.w.hi & 0x0000FFFFFFFFFFFFULL, flo = v.w.lo;
  if (e == 0x7FFF) {
    dtoa->flags |= (fhi || flo) ? DTOA_NAN : DTOA_INF;
    return max_digits;
  }
  if (e == 0 && !fhi && !flo) {
    dtoa->flags |= DTOA_ZERO;
    dtoa->digits[0] = '0';
    dtoa->exp = 0;
    return 1;
  }
  // 値 = 仮数部（整数） × 2^e2
  int e2;
  if (e == 0) {
    e2 = 1 - 16383 - 112;
  } else {
    fhi |= 1ULL << 48;
    e2 = e - 16383 - 112;
  }
  return to_decimal(fhi, flo, e2, dtoa, max_digits, fmode, max_decimals);
}

// double（printf の %e・%f・%g）。picolibc の __dtoa_engine（ryu）は、要求された桁数が最短の
// 表記より多いと、最短の桁の後ろを 0 で埋める（例: %.17g の 0.1 が 0.1 になる。正しくは
// 0.10000000000000001）ので、long double と同じ方法で正しく丸める
int ENGINE(__dtoa_engine)(uint64_t x, struct dtoa *dtoa, int max_digits, bool fmode,
                          int max_decimals) {
  dtoa->flags = 0;
  if (x >> 63)
    dtoa->flags |= DTOA_MINUS;
  int e = (x >> 52) & 0x7FF;
  uint64_t frac = x & 0x000FFFFFFFFFFFFFULL;
  if (e == 0x7FF) {
    dtoa->flags |= frac ? DTOA_NAN : DTOA_INF;
    return 0;
  }
  if (e == 0 && !frac) {
    dtoa->flags |= DTOA_ZERO;
    dtoa->digits[0] = '0';
    dtoa->exp = 0;
    return 1;
  }
  int e2;
  if (e == 0) {
    e2 = 1 - 1023 - 52;
  } else {
    frac |= 1ULL << 52;
    e2 = e - 1023 - 52;
  }
  return to_decimal(0, frac, e2, dtoa, max_digits, fmode, max_decimals);
}
