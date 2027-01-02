// <tgmath.h>: 引数の型で、float・double・long double（と複素数）の関数を選ぶマクロ。
// 整数は double とみなす。引数が 2 つ以上なら、足したときの型で決める（float と double なら double）
#ifndef _SLIMCC_TGMATH_H
#define _SLIMCC_TGMATH_H
#define __STDC_VERSION_TGMATH_H__ 202311L

#include <math.h>
#include <complex.h>

// 引数を、型だけを表す 0 に（計算はしない。整数は double に）
#define __TG_T(__x) _Generic((__x), float: 0.0F, long double: 0.0L, float _Complex: (float _Complex)0, \
  double _Complex: (double _Complex)0, long double _Complex: (long double _Complex)0, default: 0.0)
// 型から関数へ。R: 実数だけ、C: 複素数なら頭に c の付く関数、Z: いつも複素数の関数
#define __TG_R(__t, __f) _Generic((__t), float: __f##f, double: __f, long double: __f##l)
#define __TG_C(__t, __f) _Generic((__t), float: __f##f, double: __f, long double: __f##l, \
  float _Complex: c##__f##f, double _Complex: c##__f, long double _Complex: c##__f##l)
#define __TG_Z(__t, __f) _Generic((__t), float: __f##f, double: __f, long double: __f##l, \
  float _Complex: __f##f, double _Complex: __f, long double _Complex: __f##l)
#define __TG_T2(__x, __y) __TG_T(__x) + __TG_T(__y)
#define __TG_T3(__x, __y, __z) __TG_T(__x) + __TG_T(__y) + __TG_T(__z)

// 複素数も
#undef acos
#define acos(__x) __TG_C(__TG_T(__x), acos)(__x)
#undef asin
#define asin(__x) __TG_C(__TG_T(__x), asin)(__x)
#undef atan
#define atan(__x) __TG_C(__TG_T(__x), atan)(__x)
#undef acosh
#define acosh(__x) __TG_C(__TG_T(__x), acosh)(__x)
#undef asinh
#define asinh(__x) __TG_C(__TG_T(__x), asinh)(__x)
#undef atanh
#define atanh(__x) __TG_C(__TG_T(__x), atanh)(__x)
#undef cos
#define cos(__x) __TG_C(__TG_T(__x), cos)(__x)
#undef sin
#define sin(__x) __TG_C(__TG_T(__x), sin)(__x)
#undef tan
#define tan(__x) __TG_C(__TG_T(__x), tan)(__x)
#undef cosh
#define cosh(__x) __TG_C(__TG_T(__x), cosh)(__x)
#undef sinh
#define sinh(__x) __TG_C(__TG_T(__x), sinh)(__x)
#undef tanh
#define tanh(__x) __TG_C(__TG_T(__x), tanh)(__x)
#undef exp
#define exp(__x) __TG_C(__TG_T(__x), exp)(__x)
#undef log
#define log(__x) __TG_C(__TG_T(__x), log)(__x)
#undef sqrt
#define sqrt(__x) __TG_C(__TG_T(__x), sqrt)(__x)
#undef fabs
#define fabs(__x) _Generic(__TG_T(__x), float: fabsf, double: fabs, long double: fabsl, \
  float _Complex: cabsf, double _Complex: cabs, long double _Complex: cabsl)(__x)
#undef pow
#define pow(__x, __y) __TG_C(__TG_T2(__x, __y), pow)(__x, __y)
#undef carg
#define carg(__x) __TG_Z(__TG_T(__x), carg)(__x)
#undef cimag
#define cimag(__x) __TG_Z(__TG_T(__x), cimag)(__x)
#undef creal
#define creal(__x) __TG_Z(__TG_T(__x), creal)(__x)
#undef conj
#define conj(__x) __TG_Z(__TG_T(__x), conj)(__x)
#undef cproj
#define cproj(__x) __TG_Z(__TG_T(__x), cproj)(__x)

// 実数だけ
#undef cbrt
#define cbrt(__x) __TG_R(__TG_T(__x), cbrt)(__x)
#undef ceil
#define ceil(__x) __TG_R(__TG_T(__x), ceil)(__x)
#undef erf
#define erf(__x) __TG_R(__TG_T(__x), erf)(__x)
#undef erfc
#define erfc(__x) __TG_R(__TG_T(__x), erfc)(__x)
#undef exp2
#define exp2(__x) __TG_R(__TG_T(__x), exp2)(__x)
#undef expm1
#define expm1(__x) __TG_R(__TG_T(__x), expm1)(__x)
#undef floor
#define floor(__x) __TG_R(__TG_T(__x), floor)(__x)
#undef ilogb
#define ilogb(__x) __TG_R(__TG_T(__x), ilogb)(__x)
#undef lgamma
#define lgamma(__x) __TG_R(__TG_T(__x), lgamma)(__x)
#undef llrint
#define llrint(__x) __TG_R(__TG_T(__x), llrint)(__x)
#undef llround
#define llround(__x) __TG_R(__TG_T(__x), llround)(__x)
#undef log10
#define log10(__x) __TG_R(__TG_T(__x), log10)(__x)
#undef log1p
#define log1p(__x) __TG_R(__TG_T(__x), log1p)(__x)
#undef log2
#define log2(__x) __TG_R(__TG_T(__x), log2)(__x)
#undef logb
#define logb(__x) __TG_R(__TG_T(__x), logb)(__x)
#undef lrint
#define lrint(__x) __TG_R(__TG_T(__x), lrint)(__x)
#undef lround
#define lround(__x) __TG_R(__TG_T(__x), lround)(__x)
#undef nearbyint
#define nearbyint(__x) __TG_R(__TG_T(__x), nearbyint)(__x)
#undef rint
#define rint(__x) __TG_R(__TG_T(__x), rint)(__x)
#undef round
#define round(__x) __TG_R(__TG_T(__x), round)(__x)
#undef tgamma
#define tgamma(__x) __TG_R(__TG_T(__x), tgamma)(__x)
#undef trunc
#define trunc(__x) __TG_R(__TG_T(__x), trunc)(__x)
#undef atan2
#define atan2(__x, __y) __TG_R(__TG_T2(__x, __y), atan2)(__x, __y)
#undef copysign
#define copysign(__x, __y) __TG_R(__TG_T2(__x, __y), copysign)(__x, __y)
#undef fdim
#define fdim(__x, __y) __TG_R(__TG_T2(__x, __y), fdim)(__x, __y)
#undef fmax
#define fmax(__x, __y) __TG_R(__TG_T2(__x, __y), fmax)(__x, __y)
#undef fmin
#define fmin(__x, __y) __TG_R(__TG_T2(__x, __y), fmin)(__x, __y)
#undef fmod
#define fmod(__x, __y) __TG_R(__TG_T2(__x, __y), fmod)(__x, __y)
#undef hypot
#define hypot(__x, __y) __TG_R(__TG_T2(__x, __y), hypot)(__x, __y)
#undef nextafter
#define nextafter(__x, __y) __TG_R(__TG_T2(__x, __y), nextafter)(__x, __y)
#undef remainder
#define remainder(__x, __y) __TG_R(__TG_T2(__x, __y), remainder)(__x, __y)
#undef fma
#define fma(__x, __y, __z) __TG_R(__TG_T3(__x, __y, __z), fma)(__x, __y, __z)
#undef remquo
#define remquo(__x, __y, __p) __TG_R(__TG_T2(__x, __y), remquo)(__x, __y, __p)
// 型を決めるのは最初の引数だけ
#undef frexp
#define frexp(__x, __y) __TG_R(__TG_T(__x), frexp)(__x, __y)
#undef ldexp
#define ldexp(__x, __y) __TG_R(__TG_T(__x), ldexp)(__x, __y)
#undef nexttoward
#define nexttoward(__x, __y) __TG_R(__TG_T(__x), nexttoward)(__x, __y)
#undef scalbln
#define scalbln(__x, __y) __TG_R(__TG_T(__x), scalbln)(__x, __y)
#undef scalbn
#define scalbn(__x, __y) __TG_R(__TG_T(__x), scalbn)(__x, __y)

// C23 で増えたもの（math.h で見えるときだけ）
#if defined(__MONOCS__) && (__STDC_VERSION__ >= 202000L || defined(_GNU_SOURCE))
#undef acospi
#define acospi(__x) __TG_R(__TG_T(__x), acospi)(__x)
#undef asinpi
#define asinpi(__x) __TG_R(__TG_T(__x), asinpi)(__x)
#undef atanpi
#define atanpi(__x) __TG_R(__TG_T(__x), atanpi)(__x)
#undef cospi
#define cospi(__x) __TG_R(__TG_T(__x), cospi)(__x)
#undef sinpi
#define sinpi(__x) __TG_R(__TG_T(__x), sinpi)(__x)
#undef tanpi
#define tanpi(__x) __TG_R(__TG_T(__x), tanpi)(__x)
#undef exp10
#define exp10(__x) __TG_R(__TG_T(__x), exp10)(__x)
#undef exp2m1
#define exp2m1(__x) __TG_R(__TG_T(__x), exp2m1)(__x)
#undef exp10m1
#define exp10m1(__x) __TG_R(__TG_T(__x), exp10m1)(__x)
#undef log2p1
#define log2p1(__x) __TG_R(__TG_T(__x), log2p1)(__x)
#undef log10p1
#define log10p1(__x) __TG_R(__TG_T(__x), log10p1)(__x)
#undef logp1
#define logp1(__x) __TG_R(__TG_T(__x), logp1)(__x)
#undef rsqrt
#define rsqrt(__x) __TG_R(__TG_T(__x), rsqrt)(__x)
#undef roundeven
#define roundeven(__x) __TG_R(__TG_T(__x), roundeven)(__x)
#undef nextup
#define nextup(__x) __TG_R(__TG_T(__x), nextup)(__x)
#undef nextdown
#define nextdown(__x) __TG_R(__TG_T(__x), nextdown)(__x)
#undef llogb
#define llogb(__x) __TG_R(__TG_T(__x), llogb)(__x)
#undef atan2pi
#define atan2pi(__x, __y) __TG_R(__TG_T2(__x, __y), atan2pi)(__x, __y)
#undef powr
#define powr(__x, __y) __TG_R(__TG_T2(__x, __y), powr)(__x, __y)
#undef fmaximum
#define fmaximum(__x, __y) __TG_R(__TG_T2(__x, __y), fmaximum)(__x, __y)
#undef fminimum
#define fminimum(__x, __y) __TG_R(__TG_T2(__x, __y), fminimum)(__x, __y)
#undef fmaximum_mag
#define fmaximum_mag(__x, __y) __TG_R(__TG_T2(__x, __y), fmaximum_mag)(__x, __y)
#undef fminimum_mag
#define fminimum_mag(__x, __y) __TG_R(__TG_T2(__x, __y), fminimum_mag)(__x, __y)
#undef fmaximum_num
#define fmaximum_num(__x, __y) __TG_R(__TG_T2(__x, __y), fmaximum_num)(__x, __y)
#undef fminimum_num
#define fminimum_num(__x, __y) __TG_R(__TG_T2(__x, __y), fminimum_num)(__x, __y)
#undef fmaximum_mag_num
#define fmaximum_mag_num(__x, __y) __TG_R(__TG_T2(__x, __y), fmaximum_mag_num)(__x, __y)
#undef fminimum_mag_num
#define fminimum_mag_num(__x, __y) __TG_R(__TG_T2(__x, __y), fminimum_mag_num)(__x, __y)
#undef pown
#define pown(__x, __y) __TG_R(__TG_T(__x), pown)(__x, __y)
#undef rootn
#define rootn(__x, __y) __TG_R(__TG_T(__x), rootn)(__x, __y)
#undef compoundn
#define compoundn(__x, __y) __TG_R(__TG_T(__x), compoundn)(__x, __y)
#undef fromfp
#define fromfp(__x, __y, __z) __TG_R(__TG_T(__x), fromfp)(__x, __y, __z)
#undef fromfpx
#define fromfpx(__x, __y, __z) __TG_R(__TG_T(__x), fromfpx)(__x, __y, __z)
#undef ufromfp
#define ufromfp(__x, __y, __z) __TG_R(__TG_T(__x), ufromfp)(__x, __y, __z)
#undef ufromfpx
#define ufromfpx(__x, __y, __z) __TG_R(__TG_T(__x), ufromfpx)(__x, __y, __z)
#if defined(__STRICT_ANSI__) || defined(_GNU_SOURCE)
// 狭い型に丸めるもの。long double があれば、その関数
#define __TG_F(__t, __f) _Generic((__t), float: __f, double: __f, long double: __f##l)
#undef fadd
#define fadd(__x, __y) __TG_F(__TG_T2(__x, __y), fadd)(__x, __y)
#undef fsub
#define fsub(__x, __y) __TG_F(__TG_T2(__x, __y), fsub)(__x, __y)
#undef fmul
#define fmul(__x, __y) __TG_F(__TG_T2(__x, __y), fmul)(__x, __y)
#undef fdiv
#define fdiv(__x, __y) __TG_F(__TG_T2(__x, __y), fdiv)(__x, __y)
#undef fsqrt
#define fsqrt(__x) __TG_F(__TG_T(__x), fsqrt)(__x)
#undef ffma
#define ffma(__x, __y, __z) __TG_F(__TG_T3(__x, __y, __z), ffma)(__x, __y, __z)
#define dadd(__x, __y) daddl(__x, __y)
#define dsub(__x, __y) dsubl(__x, __y)
#define dmul(__x, __y) dmull(__x, __y)
#define ddiv(__x, __y) ddivl(__x, __y)
#define dsqrt(__x) dsqrtl(__x)
#define dfma(__x, __y, __z) dfmal(__x, __y, __z)
#endif
#endif

#endif
