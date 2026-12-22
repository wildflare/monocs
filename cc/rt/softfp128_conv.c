// long double（IEEE 754 binary128）の比較、整数・float・double との変換（softfp128.c の続き）

#include "softfp128_int.h"

//
// 比較（libgcc と同じ戻り値: 等しい 0、小さい -1、大きい 1、順序なしは関数ごとの値）
//

static bool is_nan(F128 a) {
  return ((a.w.hi >> 48) & EXP_MAX) == EXP_MAX && ((a.w.hi & FRAC_HI_MASK) || a.w.lo);
}

static bool is_snan(F128 a) {
  return is_nan(a) && !(a.w.hi & QUIET_HI);
}

static int compare(F128 a, F128 b) {
  bool za = !(a.w.hi << 1) && !a.w.lo, zb = !(b.w.hi << 1) && !b.w.lo;
  if (za && zb)
    return 0;
  int sa = a.w.hi >> 63, sb = b.w.hi >> 63;
  if (sa != sb)
    return sa ? -1 : 1;
  // 符号が同じなら、符号を除いたビット列の大小（負なら逆）
  U128 ma = u128(a.w.hi & ~(1ULL << 63), a.w.lo), mb = u128(b.w.hi & ~(1ULL << 63), b.w.lo);
  int c = u_cmp(ma, mb);
  return sa ? -c : c;
}

// 等しいか（quiet な比較: signaling NaN だけ無効演算）
static int cmp_eq(long double x, long double y) {
  F128 a = {.f = x}, b = {.f = y};
  if (is_nan(a) || is_nan(b)) {
    if (is_snan(a) || is_snan(b))
      raise_flags(EX_INVALID);
    return 1;
  }
  return compare(a, b) != 0;
}

// 大小（signaling な比較: NaN があれば無効演算）
static int cmp_order(long double x, long double y, int unordered) {
  F128 a = {.f = x}, b = {.f = y};
  if (is_nan(a) || is_nan(b)) {
    raise_flags(EX_INVALID);
    return unordered;
  }
  return compare(a, b);
}

int RT(__eqtf2)(long double a, long double b) { return cmp_eq(a, b); }
int RT(__netf2)(long double a, long double b) { return cmp_eq(a, b); }
int RT(__lttf2)(long double a, long double b) { return cmp_order(a, b, 2); }
int RT(__letf2)(long double a, long double b) { return cmp_order(a, b, 2); }
int RT(__gttf2)(long double a, long double b) { return cmp_order(a, b, -2); }
int RT(__getf2)(long double a, long double b) { return cmp_order(a, b, -2); }

//
// 整数との変換
//

// 0 方向に切り捨てて整数にする。bits はビット数、is_signed は符号つきか
static uint64_t to_int(long double x, int bits, bool is_signed) {
  F128 f = {.f = x};
  Unpacked u = unpack(f);
  uint64_t max = is_signed ? (1ULL << (bits - 1)) - 1 : (bits == 64 ? ~0ULL : (1ULL << bits) - 1);
  uint64_t min_mag = is_signed ? 1ULL << (bits - 1) : 0; // 負の最小値の絶対値
  if (u.cls == C_ZERO)
    return 0;
  if (u.cls == C_NAN || u.cls == C_INF) {
    raise_flags(EX_INVALID);
    if (!is_signed)
      return u.sign ? 0 : max;
    return u.sign ? (uint64_t)-(int64_t)min_mag : max;
  }
  int32_t e = u.exp - BIAS; // 値 = 1.xxx × 2^e
  if (e < 0) {
    raise_flags(EX_INEXACT);
    return 0;
  }
  if (e >= bits) {
    raise_flags(EX_INVALID);
    if (!is_signed)
      return u.sign ? 0 : max;
    return u.sign ? (uint64_t)-(int64_t)min_mag : max;
  }
  // 整数部（e + 1 ビット）と、捨てる小数部
  U128 ip = u_shr(u.sig, 112 - e);
  U128 frac = u_sub(u.sig, u_shl(ip, 112 - e));
  uint64_t mag = ip.lo;
  if (u.sign) {
    if (!is_signed) {
      raise_flags(EX_INVALID);
      return 0;
    }
    if (mag > min_mag) {
      raise_flags(EX_INVALID);
      return (uint64_t)-(int64_t)min_mag;
    }
    if (!u_is_zero(frac))
      raise_flags(EX_INEXACT);
    return (uint64_t)-(int64_t)mag;
  }
  if (mag > max) {
    raise_flags(EX_INVALID);
    return max;
  }
  if (!u_is_zero(frac))
    raise_flags(EX_INEXACT);
  return mag;
}

int RT(__fixtfsi)(long double x) { return (int)to_int(x, 32, true); }
long RT(__fixtfdi)(long double x) { return (long)to_int(x, 64, true); }
unsigned RT(__fixunstfsi)(long double x) { return (unsigned)to_int(x, 32, false); }
unsigned long RT(__fixunstfdi)(long double x) { return to_int(x, 64, false); }

static long double from_int(uint64_t mag, int sign) {
  if (!mag)
    return make_zero(0).f;
  int lead = 63 - clz64(mag);
  U128 sig = u_shl(u128(0, mag), 112 - lead);
  F128 r;
  r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)(BIAS + lead) << 48) | (sig.hi & FRAC_HI_MASK);
  r.w.lo = sig.lo;
  return r.f;
}

long double RT(__floatsitf)(int i) {
  return from_int(i < 0 ? -(uint64_t)(int64_t)i : (uint64_t)i, i < 0);
}
long double RT(__floatditf)(long i) {
  return from_int(i < 0 ? -(uint64_t)i : (uint64_t)i, i < 0);
}
long double RT(__floatunsitf)(unsigned i) { return from_int(i, 0); }
long double RT(__floatunditf)(unsigned long i) { return from_int(i, 0); }

//
// float・double との変換
//

// 小さい形式（仮数部 mant ビット、指数の最大 emax、バイアス bias）から binary128 へ（正確）
static long double extend(uint64_t bits, int mant, int ebits) {
  int sign = bits >> (mant + ebits);
  int32_t emax = (1 << ebits) - 1, bias = emax >> 1;
  int32_t e = (bits >> mant) & emax;
  uint64_t frac = bits & ((1ULL << mant) - 1);
  F128 r;
  if (e == emax) {
    if (!frac)
      return make_inf(sign).f;
    // NaN: 仮数部を上に詰め、quiet にする（signaling なら無効演算）
    if (!(frac >> (mant - 1)))
      raise_flags(EX_INVALID);
    U128 f = u_shl(u128(0, frac), 112 - mant);
    r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)EXP_MAX << 48) | (f.hi & FRAC_HI_MASK) | QUIET_HI;
    r.w.lo = f.lo;
    return r.f;
  }
  if (e == 0) {
    if (!frac)
      return make_zero(sign).f;
    // 非正規化数を正規化する
    int lead = 63 - clz64(frac);
    e = 1 - (mant - lead);
    frac = (frac << (mant - lead)) & ((1ULL << mant) - 1);
  }
  U128 f = u_shl(u128(0, frac), 112 - mant);
  r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)(e - bias + BIAS) << 48) | (f.hi & FRAC_HI_MASK);
  r.w.lo = f.lo;
  return r.f;
}

long double RT(__extendsftf2)(float x) {
  union { float f; uint32_t u; } v = {.f = x};
  return extend(v.u, 23, 8);
}

long double RT(__extenddftf2)(double x) {
  union { double d; uint64_t u; } v = {.d = x};
  return extend(v.u, 52, 11);
}

// binary128 から小さい形式へ（丸める）
static uint64_t truncate(long double x, int mant, int ebits) {
  F128 f = {.f = x};
  Unpacked u = unpack(f);
  int32_t emax = (1 << ebits) - 1, bias = emax >> 1;
  uint64_t sign = (uint64_t)u.sign << (mant + ebits);
  int ex = 0;
  if (u.cls == C_NAN) {
    if (u.snan)
      raise_flags(EX_INVALID);
    uint64_t frac = u_shr(u.sig, 112 - mant).lo;
    return sign | ((uint64_t)emax << mant) | frac | (1ULL << (mant - 1));
  }
  if (u.cls == C_INF)
    return sign | ((uint64_t)emax << mant);
  if (u.cls == C_ZERO)
    return sign;

  int32_t e = u.exp - BIAS + bias; // 小さい形式のバイアスつき指数
  // 仮数部（mant + 1 ビット）と、はみ出し分
  int sh = 112 - mant;
  uint64_t sig = u_shr(u.sig, sh).lo;
  U128 rest = u_sub(u.sig, u_shl(u_shr(u.sig, sh), sh));
  uint64_t extra = u_shl(rest, 128 - sh).hi; // はみ出し分の上位 64 ビット
  if (!u_is_zero(u_shl(rest, 128 - sh + 64)))
    extra |= 1;
  if (sh > 64 && u_shl(rest, 128 - sh).lo)
    extra |= 1;

  bool tiny = false;
  if (e <= 0) {
    tiny = true;
    int d = 1 - e;
    if (d > 63 + mant) {
      extra = (sig || extra) ? 1 : 0;
      sig = 0;
    } else {
      while (d > 0) {
        int n = d > 63 ? 63 : d;
        uint64_t out = extra & ((1ULL << n) - 1);
        extra = (extra >> n) | (sig << (64 - n)) | (out != 0);
        sig >>= n;
        d -= n;
      }
    }
    e = 0;
  }

  int rm = round_mode();
  bool inc;
  switch (rm) {
  case RM_NEAREST:
    inc = extra > 0x8000000000000000ULL || (extra == 0x8000000000000000ULL && (sig & 1));
    break;
  case RM_UP: inc = !u.sign && extra; break;
  case RM_DOWN: inc = u.sign && extra; break;
  default: inc = false;
  }
  if (extra) {
    ex |= EX_INEXACT;
    if (tiny)
      ex |= EX_UNDERFLOW;
  }
  if (inc) {
    sig++;
    if (sig >> (mant + 1)) {
      sig >>= 1;
      e++;
    }
  }
  if (e == 0 && (sig >> mant))
    e = 1;
  if (e >= emax) {
    ex |= EX_OVERFLOW | EX_INEXACT;
    raise_flags(ex);
    bool to_inf = rm == RM_NEAREST || (rm == RM_UP && !u.sign) || (rm == RM_DOWN && u.sign);
    if (to_inf)
      return sign | ((uint64_t)emax << mant);
    return sign | ((uint64_t)(emax - 1) << mant) | ((1ULL << mant) - 1);
  }
  raise_flags(ex);
  return sign | ((uint64_t)e << mant) | (sig & ((1ULL << mant) - 1));
}

float RT(__trunctfsf2)(long double x) {
  union { uint32_t u; float f; } v = {.u = (uint32_t)truncate(x, 23, 8)};
  return v.f;
}

double RT(__trunctfdf2)(long double x) {
  union { uint64_t u; double d; } v = {.u = truncate(x, 52, 11)};
  return v.d;
}
