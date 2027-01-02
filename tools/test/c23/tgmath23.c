// <tgmath.h> の、C23 で増えたマクロ（Monocs だけ。GCC 14・glibc 2.41 にはまだないものがある）: 選ばれる型と、
// かっこで囲んで直接呼んだ関数と同じ値か
#define _GNU_SOURCE
#include <stdio.h>
#include <tgmath.h>

static int n, bad;
#define C(e, want, t) do { n++; \
    if ((e) != (want) || !_Generic((e), t: 1, default: 0)) { bad++; printf("NG: %s\n", #e); } } while (0)
#define ONE(g) C(g(0.3f), (g##f)(0.3f), float); C(g(0.3), (g)(0.3), double); C(g(0.3L), (g##l)(0.3L), long double); \
    C(g(1), (g)(1), double)
#define TWO(g) C(g(1.5f, 0.7f), (g##f)(1.5f, 0.7f), float); C(g(1.5f, 2), (g)(1.5f, 2), double); \
    C(g(1.5f, 0.7), (g)(1.5f, 0.7), double); C(g(1.5f, 0.7L), (g##l)(1.5f, 0.7L), long double)
#define INT(g) C(g(1.5f, 3), (g##f)(1.5f, 3), float); C(g(2, 3LL), (g)(2, 3), double); C(g(1.5L, 3), (g##l)(1.5L, 3), long double)
#define FP(g) C(g(2.5f, FP_INT_UPWARD, 8), (g##f)(2.5f, 0, 8), float); C(g(2.5L, 1, 8), (g##l)(2.5L, 1, 8), long double)
#define NAR(g) C(g(1.1, 2.3), (g)(1.1, 2.3), float); C(g(1, 2.3L), (g##l)(1, 2.3L), float)

int main(void)
{
    ONE(acospi); ONE(asinpi); ONE(atanpi); ONE(cospi); ONE(sinpi); ONE(tanpi); ONE(exp10); ONE(exp2m1); ONE(exp10m1);
    ONE(log2p1); ONE(log10p1); ONE(logp1); ONE(rsqrt); ONE(roundeven); ONE(nextup); ONE(nextdown);
    TWO(atan2pi); TWO(powr); TWO(fmaximum); TWO(fminimum); TWO(fmaximum_mag); TWO(fminimum_mag);
    TWO(fmaximum_num); TWO(fminimum_num); TWO(fmaximum_mag_num); TWO(fminimum_mag_num);
    INT(pown); INT(rootn); INT(compoundn); FP(fromfp); FP(fromfpx); FP(ufromfp); FP(ufromfpx);
    C(llogb(8.0f), 3L, long); C(llogb(8.0L), 3L, long);
    NAR(fadd); NAR(fsub); NAR(fmul); NAR(fdiv);
    C(fsqrt(2), (fsqrt)(2), float); C(fsqrt(2.0L), fsqrtl(2.0L), float);
    C(ffma(1.1, 2, 3.3f), (ffma)(1.1, 2, 3.3f), float); C(ffma(1.1, 2, 3.3L), ffmal(1.1, 2, 3.3L), float);
    C(dadd(1.1, 2.3L), daddl(1.1, 2.3L), double); C(dsub(1.1, 2.3L), dsubl(1.1, 2.3L), double);
    C(dmul(1.1, 2.3L), dmull(1.1, 2.3L), double); C(ddiv(1.1, 2.3L), ddivl(1.1, 2.3L), double);
    C(dsqrt(2), dsqrtl(2), double); C(dfma(1.1, 2, 3.3L), dfmal(1.1, 2, 3.3L), double);
    printf("tgmath23 %d %d\n", n, bad);
}
