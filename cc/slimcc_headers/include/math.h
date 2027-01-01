#ifndef _SLIMCC_MATH_H
#define _SLIMCC_MATH_H

#include_next <math.h>

#define NAN __builtin_math_constant_nanf()
#define INFINITY __builtin_math_constant_inff()

// C23 で増えた関数（中身は Monocs の os/libc/math23.c）。前の規格では、glibc と同じく _GNU_SOURCE のときだけ見せる
#if defined(__MONOCS__) && !defined(_MONOCS_API_TABLE) && (__STDC_VERSION__ >= 202000L || defined(_GNU_SOURCE))
#define FP_INT_UPWARD               0
#define FP_INT_DOWNWARD             1
#define FP_INT_TOWARDZERO           2
#define FP_INT_TONEARESTFROMZERO    3
#define FP_INT_TONEAREST            4
#define FP_LLOGB0                   (-__LONG_MAX__)
#define FP_LLOGBNAN                 __LONG_MAX__

#define __M23_1(n) double n(double); float n##f(float); long double n##l(long double);
#define __M23_2(n) double n(double, double); float n##f(float, float); long double n##l(long double, long double);
#define __M23_N(n) double n(double, long long); float n##f(float, long long); long double n##l(long double, long long);
#define __M23_I(n) double n(double, int, unsigned int); float n##f(float, int, unsigned int); \
                   long double n##l(long double, int, unsigned int);
__M23_1(acospi) __M23_1(asinpi) __M23_1(atanpi) __M23_1(cospi) __M23_1(sinpi) __M23_1(tanpi) __M23_2(atan2pi)
__M23_1(exp2m1) __M23_1(exp10m1) __M23_1(log2p1) __M23_1(log10p1) __M23_1(logp1)
__M23_1(rsqrt) __M23_2(powr) __M23_N(pown) __M23_N(rootn) __M23_N(compoundn)
__M23_1(roundeven) __M23_1(nextup) __M23_1(nextdown)
__M23_2(fmaximum) __M23_2(fminimum) __M23_2(fmaximum_mag) __M23_2(fminimum_mag)
__M23_2(fmaximum_num) __M23_2(fminimum_num) __M23_2(fmaximum_mag_num) __M23_2(fminimum_mag_num)
__M23_I(fromfp) __M23_I(fromfpx) __M23_I(ufromfp) __M23_I(ufromfpx)
long llogb(double); long llogbf(float); long llogbl(long double);
int canonicalize(double *, const double *);
int canonicalizef(float *, const float *);
int canonicalizel(long double *, const long double *);
int totalorder(const double *, const double *);
int totalorderf(const float *, const float *);
int totalorderl(const long double *, const long double *);
int totalordermag(const double *, const double *);
int totalordermagf(const float *, const float *);
int totalordermagl(const long double *, const long double *);
double getpayload(const double *);
float getpayloadf(const float *);
long double getpayloadl(const long double *);
int setpayload(double *, double);
int setpayloadf(float *, float);
int setpayloadl(long double *, long double);
int setpayloadsig(double *, double);
int setpayloadsigf(float *, float);
int setpayloadsigl(long double *, long double);
#undef __M23_1
#undef __M23_2
#undef __M23_N
#undef __M23_I
#ifndef iscanonical
#define iscanonical(x) ((void)(__typeof__(x))(x), 1)    // どの値も、そのままの形（AArch64）
#endif

// 狭い型に 1 回だけ丸める足し算など。fadd・fmul は、プログラムが自分で作る関数の名前によく使われるので、既定の
// 規格（gnu23）では見せない。-std=c23 か _GNU_SOURCE で見える
#if defined(__STRICT_ANSI__) || defined(_GNU_SOURCE)
float fadd(double, double);
float fsub(double, double);
float fmul(double, double);
float fdiv(double, double);
float fsqrt(double);
float ffma(double, double, double);
float faddl(long double, long double);
float fsubl(long double, long double);
float fmull(long double, long double);
float fdivl(long double, long double);
float fsqrtl(long double);
float ffmal(long double, long double, long double);
double daddl(long double, long double);
double dsubl(long double, long double);
double dmull(long double, long double);
double ddivl(long double, long double);
double dsqrtl(long double);
double dfmal(long double, long double, long double);
#endif
#endif

#endif
