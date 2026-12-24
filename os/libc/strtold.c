// 10 進 → 浮動小数点: strtold・strtod・strtof と、picolibc の scanf が使う __atold_engine の代わり（picolibc より先に
// リンクされる）。桁をすべて読み、正確に持って（decimal.c）から丸める。作りと確かめ方は ldtoa.c の頭

#include <errno.h>
#include "decimal.h"

// picolibc の _u128（__int128 があればその型、なければ構造体）。どちらも x0（下位）、x1（上位）で渡る
typedef struct {
  uint64_t lo, hi;
} U128;

//
// 10 進 → binary128（strtold、scanf）。値 = m10 × 10^e10 を、最近接・偶数への丸めで binary128 にする
//

// 2^n を何回掛ければ（割れば）10 進の位が 1 つ動くか（Go の strconv の方法に倣う）
static int shift_for(int dp) {
  static const uint8_t powtab[] = {1, 3, 6, 9, 13, 16, 19, 23, 26};
  return dp < (int)sizeof(powtab) ? powtab[dp] : 27;
}

// 2 進の浮動小数点の形式
typedef struct {
  int mantbits; // 仮数部のビット数（暗黙の 1 を除く）
  int ebits;    // 指数部のビット数
  int dp_over;  // 10 進の桁の位置（dec.dp）がこれより大きければ無限大
  int dp_under; // これより小さければ 0
} Fmt;

static const Fmt fmt_f128 = {112, 15, 4934, -4967};
static const Fmt fmt_f64 = {52, 11, 310, -330};
static const Fmt fmt_f32 = {23, 8, 40, -50};

// 直前の dec_to_bin で丸めが起きたか、丸める前の値が最小の正規化数より小さかったか
// （strtod などの ERANGE に使う。glibc と同じく、アンダーフローは丸める前に判定する）
static _Thread_local bool dec_inexact, dec_tiny;

// (hi:lo) を左に n ビット
static void shl128(uint64_t *hi, uint64_t *lo, int n) {
  if (n >= 64) {
    *hi = *lo << (n - 64);
    *lo = 0;
  } else if (n > 0) {
    *hi = (*hi << n) | (*lo >> (64 - n));
    *lo <<= n;
  }
}

// 指数部が最大（無限大）のビット列
static void bits_inf(const Fmt *f, uint64_t *hi, uint64_t *lo) {
  *hi = 0;
  *lo = (1ULL << f->ebits) - 1;
  shl128(hi, lo, f->mantbits);
}

// dec の値を、最近接・偶数への丸めで形式 f のビット列（符号を除く）にする
static void dec_to_bin(const Fmt *f, uint64_t *rhi, uint64_t *rlo) {
  dec_inexact = true;
  dec_tiny = true;
  *rhi = *rlo = 0;
  if (dec.nd == 0) {
    dec_inexact = false;
    return;
  }
  if (dec.dp > f->dp_over) {
    dec_tiny = false;
    bits_inf(f, rhi, rlo);
    return;
  }
  if (dec.dp < f->dp_under)
    return;

  // [0.5, 1) に収める。値 = dec × 2^exp
  int exp = 0;
  while (dec.dp > 0) {
    int n = shift_for(dec.dp);
    dec_shift(-n);
    exp += n;
  }
  while (dec.dp < 0 || (dec.dp == 0 && dec.d[0] < 5)) {
    int n = dec.dp == 0 ? 1 : shift_for(-dec.dp);
    dec_shift(n);
    exp -= n;
  }
  // 値 = 1.xxx × 2^(exp - 1)
  exp--;
  const int bias = -((1 << (f->ebits - 1)) - 1);
  const int emax = (1 << f->ebits) - 1;
  dec_tiny = exp < bias + 1;
  if (exp < bias + 1) {
    // 非正規化数
    int n = bias + 1 - exp;
    dec_shift(-n);
    exp += n;
  }
  if (exp - bias >= emax) {
    bits_inf(f, rhi, rlo);
    return;
  }

  // mantbits + 1 ビットの整数を取り出す（偶数への丸め）
  dec_shift(1 + f->mantbits);
  int nd = dec.dp;
  bool up = dec_round_up(nd);
  dec_inexact = dec.trunc || dec.nd > nd;
  uint64_t hi = 0, lo = 0;
  for (int i = 0; i < nd; i++) {
    // (hi:lo) = (hi:lo) × 10 + digit
    uint64_t digit = i < dec.nd ? dec.d[i] : 0;
    uint64_t lo8 = lo << 3, lo2 = lo << 1;
    uint64_t hi10 = (hi << 3) + (lo >> 61) + (hi << 1) + (lo >> 63);
    uint64_t nlo = lo8 + lo2;
    hi10 += nlo < lo8;
    uint64_t nlo2 = nlo + digit;
    hi10 += nlo2 < nlo;
    hi = hi10;
    lo = nlo2;
  }
  if (up) {
    lo++;
    hi += lo == 0;
  }
  // 丸めで 2^(mantbits + 1) になった
  int top = f->mantbits + 1;
  bool carry = top >= 64 ? (hi >> (top - 64)) != 0 : (hi != 0 || (lo >> top) != 0);
  if (carry) {
    lo = (lo >> 1) | (hi << 63);
    hi >>= 1;
    exp++;
    if (exp - bias >= emax) {
      bits_inf(f, rhi, rlo);
      return;
    }
  }
  // 暗黙の 1 があるか（なければ非正規化数）
  int mb = f->mantbits;
  bool normal = mb >= 64 ? (hi >> (mb - 64)) & 1 : (lo >> mb) & 1;
  uint64_t ebits = normal ? (uint64_t)(exp - bias) : 0;
  // 仮数部（暗黙の 1 を除く）と指数部を詰める
  if (mb >= 64)
    hi &= (1ULL << (mb - 64)) - 1;
  else {
    hi = 0;
    lo &= (1ULL << mb) - 1;
  }
  uint64_t ehi = 0, elo = ebits;
  shl128(&ehi, &elo, mb);
  *rhi = hi | ehi;
  *rlo = lo | elo;
}

long double ENGINE(__atold_engine)(U128 m10, int e10) {
  F128 r;
  if (!m10.hi && !m10.lo)
    return 0.0L;
  dec_set(m10.hi, m10.lo);
  if (dec.dp + e10 > 4934 || dec.dp + e10 < -4967)
    dec.dp = dec.dp + e10 > 0 ? 4935 : -4968;
  else
    dec.dp += e10;
  dec_to_bin(&fmt_f128, &r.w.hi, &r.w.lo);
  return r.f;
}

//
// strtold: 10 進は数字をすべて読み（picolibc は 32 桁で 10 進のまま丸めるので、正しく丸まらない）、
// 16 進の浮動小数点も、値を正確に 10 進の桁にしてから同じ方法で丸める
//

static bool is_space(int c) {
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static int lower(int c) {
  return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static bool match_ci(const char *s, const char *word) {
  for (; *word; s++, word++)
    if (lower((unsigned char)*s) != *word)
      return false;
  return true;
}

static int hexval(int c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = lower(c);
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// 指数部（e または p の後）。読めたら値を返し *pp を進める。読めなければ 0（*pp は動かさない）
static long read_exponent(const char **pp) {
  const char *p = *pp + 1;
  int sign = 1;
  if (*p == '+' || *p == '-')
    sign = *p++ == '-' ? -1 : 1;
  if (*p < '0' || *p > '9')
    return 0;
  long e = 0;
  for (; *p >= '0' && *p <= '9'; p++)
    if (e < 1000000)
      e = e * 10 + (*p - '0');
  *pp = p;
  return sign * e;
}

// 文字列を読み、形式 f のビット列（符号を含む）にする。読めた終わりを *endptr に入れる
static void parse_float(const char *nptr, char **endptr, const Fmt *f, uint64_t *rhi,
                        uint64_t *rlo) {
  const char *p = nptr;
  while (is_space((unsigned char)*p))
    p++;
  bool neg = false;
  if (*p == '+' || *p == '-')
    neg = *p++ == '-';
  int sign_bit = f->mantbits + f->ebits; // 符号のビットの位置

  uint64_t hi = 0, lo = 0;
  bool any = false, nonzero = false;
  if (match_ci(p, "inf")) {
    p += match_ci(p, "infinity") ? 8 : 3;
    bits_inf(f, &hi, &lo);
    any = true;
  } else if (match_ci(p, "nan")) {
    p += 3;
    if (*p == '(') {
      const char *q = p + 1;
      while ((*q >= '0' && *q <= '9') || (lower(*q) >= 'a' && lower(*q) <= 'z') || *q == '_')
        q++;
      if (*q == ')')
        p = q + 1;
    }
    // quiet NaN（仮数部の最上位ビット）
    bits_inf(f, &hi, &lo);
    uint64_t qhi = 0, qlo = 1;
    shl128(&qhi, &qlo, f->mantbits - 1);
    hi |= qhi;
    lo |= qlo;
    any = true;
  } else if (p[0] == '0' && lower(p[1]) == 'x' &&
             (hexval((unsigned char)p[2]) >= 0 ||
              (p[2] == '.' && hexval((unsigned char)p[3]) >= 0))) {
    // 16 進: 仮数部の 128 ビットを持ち、はみ出した桁は sticky にする
    p += 2;
    uint64_t mhi = 0, mlo = 0;
    long bexp = 0;
    bool sticky = false, seen_dot = false;
    for (;; p++) {
      if (*p == '.' && !seen_dot) {
        seen_dot = true;
        continue;
      }
      int h = hexval((unsigned char)*p);
      if (h < 0)
        break;
      any = true;
      if (mhi >> 60) {
        // 128 ビットに入らない
        if (h)
          sticky = true;
        if (!seen_dot)
          bexp += 4;
      } else {
        mhi = (mhi << 4) | (mlo >> 60);
        mlo = (mlo << 4) | h;
        if (seen_dot)
          bexp -= 4;
      }
    }
    if (lower(*p) == 'p')
      bexp += read_exponent(&p);
    nonzero = mhi || mlo;
    if (nonzero) {
      int lead = 127;
      while (!((lead >= 64 ? mhi >> (lead - 64) : mlo >> lead) & 1))
        lead--;
      int half = 1 << (f->ebits - 1);
      if (lead + bexp > half + 2) {
        bits_inf(f, &hi, &lo); // 無限大
        dec_inexact = true;
        dec_tiny = false;
      } else if (lead + bexp < -(half + f->mantbits + 10)) {
        dec_inexact = dec_tiny = true; // 最小の非正規化数の半分より小さい: 0
      } else {
        dec_set(mhi, mlo);
        dec_shift((int)bexp);
        if (sticky)
          dec.trunc = true; // 捨てたビットがある: 値はわずかに大きい
        dec_to_bin(f, &hi, &lo);
      }
    }
  } else {
    // 10 進: 数字をすべて dec に入れる（先頭の 0 は除く）
    dec.nd = 0;
    dec.dp = 0;
    dec.trunc = false;
    bool seen_dot = false, leading = true;
    for (;; p++) {
      if (*p == '.' && !seen_dot) {
        seen_dot = true;
        continue;
      }
      if (*p < '0' || *p > '9')
        break;
      any = true;
      int c = *p - '0';
      if (leading && c == 0) {
        if (seen_dot)
          dec.dp--;
        continue;
      }
      leading = false;
      if (!seen_dot)
        dec.dp++;
      if (dec.nd < MAX_DIGITS - 40)
        dec.d[dec.nd++] = c;
      else if (c)
        dec.trunc = true;
    }
    if (any && lower(*p) == 'e') {
      long e = read_exponent(&p);
      long dp = dec.dp + e;
      dec.dp = dp > 100000 ? 100000 : dp < -100000 ? -100000 : (int)dp;
    }
    dec_trim();
    nonzero = dec.nd != 0;
    dec_to_bin(f, &hi, &lo);
  }

  if (!any) {
    if (endptr)
      *endptr = (char *)nptr;
    *rhi = *rlo = 0;
    return;
  }
  if (endptr)
    *endptr = (char *)p;
  // 範囲外: 無限大になった、または丸めが起きて 0・非正規化数になった（glibc と同じ。
  // ちょうど表せる非正規化数はアンダーフローではない）
  if (nonzero) {
    uint64_t ehi = hi, elo = lo;
    // 指数部を取り出す
    int mb = f->mantbits;
    uint64_t e = mb >= 64 ? ehi >> (mb - 64) : (elo >> mb) | (ehi << (64 - mb));
    e &= (1ULL << f->ebits) - 1;
    if (e == (1ULL << f->ebits) - 1 || (dec_tiny && dec_inexact))
      errno = ERANGE;
  }
  if (neg) {
    uint64_t shi = 0, slo = 1;
    shl128(&shi, &slo, sign_bit);
    hi |= shi;
    lo |= slo;
  }
  *rhi = hi;
  *rlo = lo;
}

long double ENGINE(strtold)(const char *nptr, char **endptr) {
  F128 r;
  parse_float(nptr, endptr, &fmt_f128, &r.w.hi, &r.w.lo);
  return r.f;
}

double ENGINE(strtod)(const char *nptr, char **endptr) {
  uint64_t hi, lo;
  parse_float(nptr, endptr, &fmt_f64, &hi, &lo);
  union { uint64_t u; double d; } v = {.u = lo};
  return v.d;
}

float ENGINE(strtof)(const char *nptr, char **endptr) {
  uint64_t hi, lo;
  parse_float(nptr, endptr, &fmt_f32, &hi, &lo);
  union { uint32_t u; float f; } v = {.u = (uint32_t)lo};
  return v.f;
}
