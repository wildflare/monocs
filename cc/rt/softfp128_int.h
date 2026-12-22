// binary128 のソフトウェア演算の共通の部分: 128 ビットの整数の操作、分解と組み立て、丸め（softfp128.c と softfp128_conv.c が読む）
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef RT_TEST
#define RT(name) rt_##name // テストでは libgcc と並べて呼ぶので、名前を変える
#else
#define RT(name) name
#endif

typedef union {
  long double f;
  struct {
    uint64_t lo, hi;
  } w;
} F128;

typedef struct {
  uint64_t hi, lo;
} U128;

// 例外フラグ（FPSR のビット）
#define EX_INVALID 0x01
#define EX_DIVZERO 0x02
#define EX_OVERFLOW 0x04
#define EX_UNDERFLOW 0x08
#define EX_INEXACT 0x10

enum { RM_NEAREST, RM_UP, RM_DOWN, RM_ZERO };

#define EXP_MAX 0x7FFF
#define BIAS 16383
#define FRAC_HI_MASK 0x0000FFFFFFFFFFFFULL // hi の仮数部（48 ビット）
#define HIDDEN_HI 0x0001000000000000ULL    // hi の暗黙の 1（ビット 112）
#define QUIET_HI 0x0000800000000000ULL     // NaN の quiet ビット

// FPCR の丸めモード、FPSR の例外フラグ（マクロにする。理由は下の 128 ビットの操作と同じ）
#define round_mode() ({                                                       \
  uint64_t rm_fpcr;                                                           \
  __asm__ volatile("mrs %0, fpcr" : "=r"(rm_fpcr));                           \
  (int)((rm_fpcr >> 22) & 3);                                                 \
})

#define raise_flags(e) do {                                                   \
  int rf_ex = (e);                                                            \
  if (rf_ex) {                                                                \
    uint64_t rf_fpsr;                                                         \
    __asm__ volatile("mrs %0, fpsr" : "=r"(rf_fpsr));                         \
    rf_fpsr |= rf_ex;                                                         \
    __asm__ volatile("msr fpsr, %0" : : "r"(rf_fpsr));                        \
  }                                                                           \
} while (0)

//
// 128 ビットの整数
//

// 小さな操作はマクロにする（slimcc はインライン展開をしないので、関数にすると呼び出しと構造体の
// 受け渡しが大半の時間を占め、GCC でコンパイルしたものの約 20 倍遅かった）。引数は 1 回だけ評価する
#define u128(h, l) ((U128){(h), (l)})

#define u_is_zero(a) ({ U128 uz_a = (a); !uz_a.hi && !uz_a.lo; })

#define u_cmp(a, b) ({                                                        \
  U128 uc_a = (a), uc_b = (b);                                                \
  uc_a.hi != uc_b.hi ? (uc_a.hi < uc_b.hi ? -1 : 1)                           \
  : uc_a.lo != uc_b.lo ? (uc_a.lo < uc_b.lo ? -1 : 1) : 0;                    \
})

#define u_add(a, b) ({                                                        \
  U128 ua_a = (a), ua_b = (b);                                                \
  U128 ua_r = {ua_a.hi + ua_b.hi, ua_a.lo + ua_b.lo};                         \
  ua_r.hi += ua_r.lo < ua_a.lo;                                               \
  ua_r;                                                                       \
})

#define u_sub(a, b) ({                                                        \
  U128 us_a = (a), us_b = (b);                                                \
  U128 us_r = {us_a.hi - us_b.hi, us_a.lo - us_b.lo};                         \
  us_r.hi -= us_a.lo < us_b.lo;                                               \
  us_r;                                                                       \
})

#define u_shl(a, n) ({                                                        \
  U128 ul_a = (a);                                                            \
  int ul_n = (n);                                                             \
  ul_n == 0 ? ul_a                                                            \
  : ul_n >= 128 ? u128(0, 0)                                                  \
  : ul_n >= 64 ? u128(ul_a.lo << (ul_n - 64), 0)                              \
  : u128((ul_a.hi << ul_n) | (ul_a.lo >> (64 - ul_n)), ul_a.lo << ul_n);      \
})

#define u_shr(a, n) ({                                                        \
  U128 ur_a = (a);                                                            \
  int ur_n = (n);                                                             \
  ur_n == 0 ? ur_a                                                            \
  : ur_n >= 128 ? u128(0, 0)                                                  \
  : ur_n >= 64 ? u128(0, ur_a.hi >> (ur_n - 64))                              \
  : u128(ur_a.hi >> ur_n, (ur_a.lo >> ur_n) | (ur_a.hi << (64 - ur_n)));      \
})

#define clz64(x) ({                                                           \
  uint64_t cz_n, cz_x = (x);                                                  \
  __asm__("clz %0, %1" : "=r"(cz_n) : "r"(cz_x)); /* x が 0 なら 64 */        \
  (int)cz_n;                                                                  \
})

#define u_clz(a) ({ U128 ucz_a = (a); ucz_a.hi ? clz64(ucz_a.hi) : 64 + clz64(ucz_a.lo); })

// 64 × 64 → 128
static inline U128 mul64(uint64_t a, uint64_t b) {
  uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
  uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
  uint64_t mid = (p00 >> 32) + (uint32_t)p01 + (uint32_t)p10;
  return u128(p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32), (mid << 32) | (uint32_t)p00);
}

//
// 分解と組み立て
//

// 仮数部 sig（暗黙の 1 を含む。正規化数ならビット 112 が 1）と、はみ出し分 extra（上位ほど重い。
// 最上位ビットが 0.5 ulp）を、丸めて binary128 にする。exp は sig のビット 112 の位置に対する
// バイアスつきの指数（0 以下なら非正規化数か、アンダーフロー）
static inline F128 round_pack_s(int sign, int32_t exp, uint64_t sh, uint64_t sl, uint64_t extra, int *ex) {
  int rm = round_mode();
  bool tiny = false;

  if (exp <= 0) {
    // 非正規化数（アンダーフローは丸める前に判定する）
    int n = 1 - exp;
    tiny = true;
    if (n >= 128 + 64) {
      extra = (sh | sl) != 0 || extra;
      sh = sl = 0;
    } else {
      // sh:sl:extra を n だけ右へ（はみ出したビットは extra の最下位にまとめる）
      while (n > 0) {
        int k = n > 63 ? 63 : n;
        uint64_t out = extra & ((1ULL << k) - 1);
        extra = (extra >> k) | (sl << (64 - k)) | (out != 0);
        sl = (sl >> k) | (sh << (64 - k));
        sh >>= k;
        n -= k;
      }
    }
    exp = 0;
  }

  bool inc;
  switch (rm) {
  case RM_NEAREST:
    inc = extra > 0x8000000000000000ULL || (extra == 0x8000000000000000ULL && (sl & 1));
    break;
  case RM_UP:
    inc = !sign && extra;
    break;
  case RM_DOWN:
    inc = sign && extra;
    break;
  default:
    inc = false;
  }
  if (extra) {
    *ex |= EX_INEXACT;
    if (tiny)
      *ex |= EX_UNDERFLOW;
  }
  if (inc) {
    sl++;
    sh += sl == 0;
    if (sh >= (HIDDEN_HI << 1)) {
      // 繰り上がり（仮数部が 2 になった）
      sl = (sl >> 1) | (sh << 63);
      sh >>= 1;
      exp++;
    }
  }
  if (exp == 0 && (sh & HIDDEN_HI))
    exp = 1; // 非正規化数が丸めで最小の正規化数になった

  F128 r;
  if (exp >= EXP_MAX) {
    *ex |= EX_OVERFLOW | EX_INEXACT;
    bool to_inf = rm == RM_NEAREST || (rm == RM_UP && !sign) || (rm == RM_DOWN && sign);
    if (to_inf) {
      r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)EXP_MAX << 48);
      r.w.lo = 0;
    } else {
      r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)(EXP_MAX - 1) << 48) | FRAC_HI_MASK;
      r.w.lo = ~0ULL;
    }
    return r;
  }
  r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)exp << 48) | (sh & FRAC_HI_MASK);
  r.w.lo = sl;
  return r;
}

static inline F128 round_pack(int sign, int32_t exp, U128 sig, uint64_t extra, int *ex) {
  return round_pack_s(sign, exp, sig.hi, sig.lo, extra, ex);
}

typedef struct {
  int sign;
  int32_t exp; // バイアスつき。非正規化数は正規化したときの値（1 以下）
  U128 sig;    // 暗黙の 1 を含み、ビット 112 が先頭（0 のときは 0）
  enum { C_ZERO, C_NORMAL, C_INF, C_NAN } cls;
  bool snan;
} Unpacked;

static inline Unpacked unpack(F128 a) {
  Unpacked u;
  u.sign = a.w.hi >> 63;
  int32_t e = (a.w.hi >> 48) & EXP_MAX;
  U128 frac = u128(a.w.hi & FRAC_HI_MASK, a.w.lo);
  u.snan = false;
  if (e == EXP_MAX) {
    u.cls = u_is_zero(frac) ? C_INF : C_NAN;
    u.snan = u.cls == C_NAN && !(frac.hi & QUIET_HI);
    u.exp = e;
    u.sig = frac;
    return u;
  }
  if (e == 0) {
    if (u_is_zero(frac)) {
      u.cls = C_ZERO;
      u.exp = 0;
      u.sig = frac;
      return u;
    }
    // 非正規化数を正規化する
    int sh = u_clz(frac) - 15;
    u.sig = u_shl(frac, sh);
    u.exp = 1 - sh;
    u.cls = C_NORMAL;
    return u;
  }
  u.cls = C_NORMAL;
  u.exp = e;
  u.sig = u128(frac.hi | HIDDEN_HI, frac.lo);
  return u;
}

// 無効演算の結果の NaN（libgcc の aarch64 と同じく、正の符号で仮数部がすべて 1）
static inline F128 make_nan_default(void) {
  F128 r;
  r.w.hi = 0x7FFFFFFFFFFFFFFFULL;
  r.w.lo = ~0ULL;
  return r;
}

static inline F128 make_inf(int sign) {
  F128 r;
  r.w.hi = ((uint64_t)sign << 63) | ((uint64_t)EXP_MAX << 48);
  r.w.lo = 0;
  return r;
}

static inline F128 make_zero(int sign) {
  F128 r;
  r.w.hi = (uint64_t)sign << 63;
  r.w.lo = 0;
  return r;
}

// NaN を含む二項演算の結果（libgcc の aarch64 と同じ選び方: a が quiet で b が signaling なら b、
// そうでなければ a の NaN を使い、quiet にする。signaling NaN があれば無効演算）
static inline F128 propagate_nan(F128 a, F128 b, int *ex) {
  Unpacked ua = unpack(a), ub = unpack(b);
  if (ua.snan || ub.snan)
    *ex |= EX_INVALID;
  F128 r;
  if (ua.cls == C_NAN && ub.cls == C_NAN)
    r = (!ua.snan && ub.snan) ? b : a;
  else
    r = ua.cls == C_NAN ? a : b;
  r.w.hi |= QUIET_HI;
  return r;
}
