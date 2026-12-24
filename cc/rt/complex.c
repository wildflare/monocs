// 複素数の掛け算・割り算（libgcc の __mulsc3・__muldc3・__multc3・__divsc3・__divdc3・__divtc3 の代わり。
// 2026-12-11）
//
// slimcc は、両方が複素数の * / をこれらの呼び出しにする（cc/parse_complex.c。GCC と同じ）。C の規格の
// 附属書 G のとおり、inf・NaN を含むときも無限大を無限大として返す。
// 結果を libgcc（GCC 14、aarch64）と 1 ビットも違わないようにするため、手順・定数・積和（fma）の
// 使いどころを libgcc の機械語に合わせた（Pi 5 の libgcc.a を逆アセンブルして確かめた）:
//   - 掛け算: 4 つの積を別々に丸めてから足し引きする（積和にしない）。float は float のまま。
//   - double の割り算: 大きい方で割る形（Smith の方法）に、値を 2^52 倍などにずらす手順を足したもの
//     （GCC 12 からの形）。a * ratio + b などは積和（fma）。
//   - float の割り算: double で (a*c + b*d) / (c*c + d*d) を計算して float に丸める（積和あり）。
//   - long double の割り算: double と同じ手順（積和なし。long double は演算が関数なので）。
// 試験は cc/test-a64/complex/rt_test.c（libgcc と乱数・特別な値で比べる。make cc-test の 8g）。

#include <stdint.h>

#ifndef CX_NAME
#define CX_NAME(x) __##x
#endif

double fma(double, double, double);

static inline int cx_isnan_d(double x) { return x != x; }
static inline int cx_isinf_d(double x) { return x - x != x - x && x == x; }
static inline double cx_fabs_d(double x) { return x < 0 ? -x : (x == 0 ? 0.0 : x); }
static inline double cx_copysign_d(double x, double s) {
  union { double d; uint64_t u; } a = {x}, b = {s};
  a.u = (a.u & ~(1ULL << 63)) | (b.u & (1ULL << 63));
  return a.d;
}
static inline int cx_isnan_f(float x) { return x != x; }
static inline int cx_isinf_f(float x) { return x - x != x - x && x == x; }
static inline float cx_fabs_f(float x) { return x < 0 ? -x : (x == 0 ? 0.0f : x); }
static inline float cx_copysign_f(float x, float s) {
  union { float f; uint32_t u; } a = {x}, b = {s};
  a.u = (a.u & ~(1U << 31)) | (b.u & (1U << 31));
  return a.f;
}
static inline int cx_isnan_l(long double x) { return x != x; }
static inline int cx_isinf_l(long double x) { return x - x != x - x && x == x; }
static inline long double cx_fabs_l(long double x) { return x < 0 ? -x : (x == 0 ? 0.0L : x); }
static inline long double cx_copysign_l(long double x, long double s) {
  union { long double l; uint64_t u[2]; } a = {x}, b = {s};
  a.u[1] = (a.u[1] & ~(1ULL << 63)) | (b.u[1] & (1ULL << 63));
  return a.l;
}

static const union { uint32_t u; float f; } cx_inf = {0x7f800000};
#define CX_INF_F (cx_inf.f)

// 掛け算（libgcc2.c と同じ手順。型ごとに展開する）
#define CX_MUL(NAME, T, CT, SFX, INF)                                         \
  CT CX_NAME(NAME)(T a, T b, T c, T d) {                                      \
    T ac = a * c;                                                             \
    T bd = b * d;                                                             \
    T ad = a * d;                                                             \
    T bc = b * c;                                                             \
    T x = ac - bd;                                                            \
    T y = ad + bc;                                                            \
    if (cx_isnan_##SFX(x) && cx_isnan_##SFX(y)) {                             \
      int recalc = 0;                                                         \
      if (cx_isinf_##SFX(a) || cx_isinf_##SFX(b)) {                           \
        a = cx_copysign_##SFX(cx_isinf_##SFX(a) ? 1 : 0, a);                  \
        b = cx_copysign_##SFX(cx_isinf_##SFX(b) ? 1 : 0, b);                  \
        if (cx_isnan_##SFX(c)) c = cx_copysign_##SFX(0, c);                   \
        if (cx_isnan_##SFX(d)) d = cx_copysign_##SFX(0, d);                   \
        recalc = 1;                                                           \
      }                                                                       \
      if (cx_isinf_##SFX(c) || cx_isinf_##SFX(d)) {                           \
        c = cx_copysign_##SFX(cx_isinf_##SFX(c) ? 1 : 0, c);                  \
        d = cx_copysign_##SFX(cx_isinf_##SFX(d) ? 1 : 0, d);                  \
        if (cx_isnan_##SFX(a)) a = cx_copysign_##SFX(0, a);                   \
        if (cx_isnan_##SFX(b)) b = cx_copysign_##SFX(0, b);                   \
        recalc = 1;                                                           \
      }                                                                       \
      if (!recalc && (cx_isinf_##SFX(ac) || cx_isinf_##SFX(bd) ||             \
                      cx_isinf_##SFX(ad) || cx_isinf_##SFX(bc))) {            \
        if (cx_isnan_##SFX(a)) a = cx_copysign_##SFX(0, a);                   \
        if (cx_isnan_##SFX(b)) b = cx_copysign_##SFX(0, b);                   \
        if (cx_isnan_##SFX(c)) c = cx_copysign_##SFX(0, c);                   \
        if (cx_isnan_##SFX(d)) d = cx_copysign_##SFX(0, d);                   \
        recalc = 1;                                                           \
      }                                                                       \
      if (recalc) {                                                           \
        T p = a * c, q = b * d, r = a * d, s = b * c;                         \
        x = (INF) * (p - q);                                                  \
        y = (INF) * (r + s);                                                  \
      }                                                                       \
    }                                                                         \
    CT res;                                                                   \
    __real__ res = x;                                                         \
    __imag__ res = y;                                                         \
    return res;                                                               \
  }

CX_MUL(mulsc3, float, float _Complex, f, CX_INF_F)
CX_MUL(muldc3, double, double _Complex, d, (double)CX_INF_F)
CX_MUL(multc3, long double, long double _Complex, l, (long double)CX_INF_F)

// 割り算の終わり: NaN + NaN i になったときに無限大・0 を取り戻す（3 つの型で同じ）
#define CX_DIV_RECOVER(T, SFX, INF)                                           \
  if (cx_isnan_##SFX(x) && cx_isnan_##SFX(y)) {                               \
    if (c == 0 && d == 0 && (!cx_isnan_##SFX(a) || !cx_isnan_##SFX(b))) {     \
      T inf = cx_copysign_##SFX(INF, c);                                      \
      x = inf * a;                                                            \
      y = inf * b;                                                            \
    } else if ((cx_isinf_##SFX(a) || cx_isinf_##SFX(b)) &&                    \
               !cx_isinf_##SFX(c) && !cx_isnan_##SFX(c) &&                    \
               !cx_isinf_##SFX(d) && !cx_isnan_##SFX(d)) {                    \
      a = cx_copysign_##SFX(cx_isinf_##SFX(a) ? 1 : 0, a);                    \
      b = cx_copysign_##SFX(cx_isinf_##SFX(b) ? 1 : 0, b);                    \
      T p = a * c, q = b * d, r = b * c, s = a * d;                           \
      x = (INF) * (p + q);                                                    \
      y = (INF) * (r - s);                                                    \
    } else if ((cx_isinf_##SFX(c) || cx_isinf_##SFX(d)) &&                    \
               !cx_isinf_##SFX(a) && !cx_isnan_##SFX(a) &&                    \
               !cx_isinf_##SFX(b) && !cx_isnan_##SFX(b)) {                    \
      c = cx_copysign_##SFX(cx_isinf_##SFX(c) ? 1 : 0, c);                    \
      d = cx_copysign_##SFX(cx_isinf_##SFX(d) ? 1 : 0, d);                    \
      T p = a * c, q = b * d, r = b * c, s = a * d;                           \
      x = (T)0 * (p + q);                                                     \
      y = (T)0 * (r - s);                                                     \
    }                                                                         \
  }

float _Complex CX_NAME(divsc3)(float a, float b, float c, float d) {
  double da = a, db = b, dc = c, dd = d;
  double denom = fma(dc, dc, dd * dd);
  float x = (float)(fma(da, dc, db * dd) / denom);
  float y = (float)(fma(db, dc, -(da * dd)) / denom);
  CX_DIV_RECOVER(float, f, CX_INF_F)
  float _Complex res;
  __real__ res = x;
  __imag__ res = y;
  return res;
}

// double・long double の割り算。MADD(p, q, r) は p * q + r（double は積和、long double は別々に丸める）
#define CX_DIV(NAME, T, CT, SFX, INF, BIG, MIN_, EPS, SCAL, MADD)                \
  CT CX_NAME(NAME)(T a, T b, T c, T d) {                                         \
    const T rbig = (BIG) / 2, rmin = (MIN_), rmin2 = (EPS), rminscal = (SCAL);   \
    const T rmax2 = rbig * rmin2;                                                \
    T denom, ratio, x, y;                                                        \
    if (cx_fabs_##SFX(c) < cx_fabs_##SFX(d)) {                                   \
      if (cx_fabs_##SFX(d) >= rbig) {                                            \
        a = a / 2; b = b / 2; c = c / 2; d = d / 2;                              \
      }                                                                          \
      if (cx_fabs_##SFX(d) < rmin2) {                                            \
        a = a * rminscal; b = b * rminscal; c = c * rminscal; d = d * rminscal;  \
      } else if ((cx_fabs_##SFX(a) < rmin && cx_fabs_##SFX(b) < rmax2 &&         \
                  cx_fabs_##SFX(d) < rmax2) ||                                   \
                 (cx_fabs_##SFX(b) < rmin && cx_fabs_##SFX(a) < rmax2 &&         \
                  cx_fabs_##SFX(d) < rmax2)) {                                   \
        a = a * rminscal; b = b * rminscal; c = c * rminscal; d = d * rminscal;  \
      }                                                                          \
      ratio = c / d;                                                             \
      denom = MADD(c, ratio, d);                                                 \
      if (cx_fabs_##SFX(ratio) > rmin) {                                         \
        x = MADD(a, ratio, b) / denom;                                           \
        y = MADD(b, ratio, -a) / denom;                                          \
      } else {                                                                   \
        x = MADD(a / d, c, b) / denom;                                           \
        y = MADD(b / d, c, -a) / denom;                                          \
      }                                                                          \
    } else {                                                                     \
      if (cx_fabs_##SFX(c) >= rbig) {                                            \
        a = a / 2; b = b / 2; c = c / 2; d = d / 2;                              \
      }                                                                          \
      if (cx_fabs_##SFX(c) < rmin2) {                                            \
        a = a * rminscal; b = b * rminscal; c = c * rminscal; d = d * rminscal;  \
      } else if ((cx_fabs_##SFX(a) < rmin && cx_fabs_##SFX(b) < rmax2 &&         \
                  cx_fabs_##SFX(c) < rmax2) ||                                   \
                 (cx_fabs_##SFX(b) < rmin && cx_fabs_##SFX(a) < rmax2 &&         \
                  cx_fabs_##SFX(c) < rmax2)) {                                   \
        a = a * rminscal; b = b * rminscal; c = c * rminscal; d = d * rminscal;  \
      }                                                                          \
      ratio = d / c;                                                             \
      denom = MADD(d, ratio, c);                                                 \
      if (cx_fabs_##SFX(ratio) > rmin) {                                         \
        x = MADD(b, ratio, a) / denom;                                           \
        y = MADD(-a, ratio, b) / denom;                                          \
      } else {                                                                   \
        x = MADD(b / c, d, a) / denom;                                           \
        y = MADD(-(a / c), d, b) / denom;                                        \
      }                                                                          \
    }                                                                            \
    CX_DIV_RECOVER(T, SFX, INF)                                                  \
    CT res;                                                                      \
    __real__ res = x;                                                            \
    __imag__ res = y;                                                            \
    return res;                                                                  \
  }

#define CX_MADD_D(p, q, r) fma((p), (q), (r))
#define CX_MADD_L(p, q, r) ((p) * (q) + (r))

CX_DIV(divdc3, double, double _Complex, d, (double)CX_INF_F, 0x1.fffffffffffffp+1023,
       0x1p-1022, 0x1p-52, 0x1p52, CX_MADD_D)
CX_DIV(divtc3, long double, long double _Complex, l, (long double)CX_INF_F,
       0x1.ffffffffffffffffffffffffffffp+16383L, 0x1p-16382L, 0x1p-112L, 0x1p112L, CX_MADD_L)
