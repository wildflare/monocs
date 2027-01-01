// C23 で増えた数学関数（2027-01-01）: picolibc にないもの。宣言は cc/slimcc_headers/include/math.h（アプリ用）。
// どれも、picolibc の C17 までの関数（sin・pow・fma など）の上に作る。float・double・long double の中身は同じなので、
// math23_type.h を型を変えて 3 回読む。誤差は sinpi などで 1〜2 ulp（sh tools/libc/test_math23.sh で確かめる）

#define _GNU_SOURCE
#include <errno.h>
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdint.h>

// 丸めの向き（fromfp など。cc/slimcc_headers/include/math.h と同じ）
enum { M23_UPWARD, M23_DOWNWARD, M23_TOWARDZERO, M23_TONEARESTFROMZERO, M23_TONEAREST };
#undef FP_INT_UPWARD
#undef FP_INT_DOWNWARD
#undef FP_INT_TOWARDZERO
#undef FP_INT_TONEARESTFROMZERO
#define FP_INT_UPWARD               M23_UPWARD
#define FP_INT_DOWNWARD             M23_DOWNWARD
#define FP_INT_TOWARDZERO           M23_TOWARDZERO
#define FP_INT_TONEARESTFROMZERO    M23_TONEARESTFROMZERO

// 共通: 仮数のビット数から決まるもの。MAX_ODD より大きい数はすべて偶数
#define QUIET       ((BITS)1 << (MANT_DIG - 2))
#define SIGN        ((BITS)1 << (sizeof(T) * 8 - 1))
#define INF_BITS    ((SIGN - 1) & ~(((BITS)1 << (MANT_DIG - 1)) - 1))
#define MAX_ODD     (2 / EPS)
#define TO_BITS(v)  ((union { T f; BITS b; }){.f = (v)}.b)
#define FROM_BITS(v) ((union { BITS b; T f; }){.b = (v)}.f)

#define T float
#define N(x) x##f
#define BITS uint32_t
#define MANT_DIG FLT_MANT_DIG
#define MAX_EXP FLT_MAX_EXP
#define EPS FLT_EPSILON
#define PI_HI 0x1.921fb6p+1f
#define PI_LO -0x1.777a5cp-24f
#define LN2 0x1.62e43p-1f
#define LN10 0x1.26bb1cp+1f
#define LOG2E 0x1.715476p+0f
#define LOG10E 0x1.bcb7b2p-2f
#include "math23_type.h"
#undef T
#undef N
#undef BITS
#undef MANT_DIG
#undef MAX_EXP
#undef EPS
#undef PI_HI
#undef PI_LO
#undef LN2
#undef LN10
#undef LOG2E
#undef LOG10E

#define T double
#define N(x) x
#define BITS uint64_t
#define MANT_DIG DBL_MANT_DIG
#define MAX_EXP DBL_MAX_EXP
#define EPS DBL_EPSILON
#define PI_HI 0x1.921fb54442d18p+1
#define PI_LO 0x1.1a62633145c07p-53
#define LN2 0x1.62e42fefa39efp-1
#define LN10 0x1.26bb1bbb55516p+1
#define LOG2E 0x1.71547652b82fep+0
#define LOG10E 0x1.bcb7b1526e50ep-2
#include "math23_type.h"
#undef T
#undef N
#undef BITS
#undef MANT_DIG
#undef MAX_EXP
#undef EPS
#undef PI_HI
#undef PI_LO
#undef LN2
#undef LN10
#undef LOG2E
#undef LOG10E

#define T long double
#define N(x) x##l
#define BITS unsigned __int128
#define MANT_DIG LDBL_MANT_DIG
#define MAX_EXP LDBL_MAX_EXP
#define EPS LDBL_EPSILON
#define PI_HI 3.14159265358979323846264338327950288419716939937510582097494459231L
#define PI_LO 8.67181013012378102479704402604335225410541449e-35L
#define LN2 0.693147180559945309417232121458176568075500134360255254120680L
#define LN10 2.30258509299404568401799145468436420760110148862877297603333L
#define LOG2E 1.44269504088896340735992468100189213742664595415298593413545L
#define LOG10E 0.434294481903251827651128918916605082294397005803666566114454L
#include "math23_type.h"

// 狭い型に 1 回だけ丸める（fadd は double 2 つを足して float に、daddl は long double 2 つを double に）
float fadd(double x, double y) { return (float)odd_add(x, y); }
float fsub(double x, double y) { return (float)odd_add(x, -y); }
float fmul(double x, double y) { return (float)odd_mul(x, y); }
float fdiv(double x, double y) { return (float)odd_div(x, y); }
float fsqrt(double x) { return (float)odd_sqrt(x); }
float ffma(double x, double y, double z) { return (float)odd_fma(x, y, z); }
float faddl(long double x, long double y) { return (float)odd_addl(x, y); }
float fsubl(long double x, long double y) { return (float)odd_addl(x, -y); }
float fmull(long double x, long double y) { return (float)odd_mull(x, y); }
float fdivl(long double x, long double y) { return (float)odd_divl(x, y); }
float fsqrtl(long double x) { return (float)odd_sqrtl(x); }
float ffmal(long double x, long double y, long double z) { return (float)odd_fmal(x, y, z); }
double daddl(long double x, long double y) { return (double)odd_addl(x, y); }
double dsubl(long double x, long double y) { return (double)odd_addl(x, -y); }
double dmull(long double x, long double y) { return (double)odd_mull(x, y); }
double ddivl(long double x, long double y) { return (double)odd_divl(x, y); }
double dsqrtl(long double x) { return (double)odd_sqrtl(x); }
double dfmal(long double x, long double y, long double z) { return (double)odd_fmal(x, y, z); }
