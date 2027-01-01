// C23 の数学関数（os/libc/math23.c）の確かめ。中身を my_ の付いた名前で読み込み、glibc（2.41 にあるもの）・mpmath と比べる
//   sh tools/libc/test_math23.sh
// double・float は、glibc の long double 版を正しい値とみなして誤差（ulp）を数える。long double は「名前 型 入力 出力」を
// 出して test_math23.py が mpmath で調べる
#define _GNU_SOURCE
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "math23_names.h"       // test_math23.sh が作る: #define sinpi my_sinpi …
#include "../../os/libc/math23.c"
#include "math23_undef.h"
#undef signbit
#define signbit(x) __builtin_signbit(x)

static int bad;
static unsigned long long seed = 1;
static double rnd(void) { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (double)(seed >> 11) * 0x1p-53; }

static double worst;
static void ulp(const char *name, double got, long double want, double eps, double mn, double x)
{
    if (isnan(want) && isnan(got)) return;
    if (fabsl(want) > (eps == FLT_EPSILON ? (long double)FLT_MAX : (long double)DBL_MAX)) want = copysignl(INFINITY, want);
    if (got == want || (isinf(want) && got == want)) { if (signbit(got) != signbit((double)want) && want == 0) { printf("sign %s %a: %g\n", name, x, got); bad++; } return; }
    long double a = fabsl(want) < mn ? mn : fabsl(want);
    int e; frexpl(a, &e);
    double u = (double)(fabsl(got - want) / ldexpl(eps, e - 1));
    if (isnan(got) != isnan(want) || u > 3) {
        if (bad++ < 40) printf("BAD %s(%a) = %a want %La (%.1f ulp)\n", name, x, got, want, u);
    }
    if (u > worst) worst = u;
}

// 特別な入力と、広い範囲の乱数
static const double sp[] = {0, -0.0, 0.25, 0.5, 0.75, 1, 1.25, 1.5, 2, 2.5, 3, 3.5, 4, 7, 15, 100, 101.5, 0x1p52, 0x1p53, 1e300, INFINITY, NAN,
                            0x1p-1074, 0x1p-1022, 1e-300, 1e-20, 0x1p-53, 0.1, 0.499999, 0.5000001, 1e5 + .25};
#define NSP (int)(sizeof sp / sizeof *sp)
static double input(int i, double top)
{
    if (i < NSP) return sp[i];
    if (i < 2 * NSP) return -sp[i - NSP];
    double v = i % 3 == 0 ? (rnd() * 2 - 1) * top : i % 3 == 1 ? (rnd() * 2 - 1) * 2 : ldexp(rnd() * 2 - 1, -(int)(rnd() * 60));
    return v;
}
#define N1(fn, top) do { worst = 0; for (int i = 0; i < 200000; i++) { double x = input(i, top); ulp(#fn, my_##fn(x), fn##l(x), DBL_EPSILON, DBL_MIN, x); } \
    double d = worst; worst = 0; for (int i = 0; i < 200000; i++) { float x = (float)input(i, top); ulp(#fn "f", my_##fn##f(x), fn##l(x), FLT_EPSILON, FLT_MIN, x); } \
    printf("%-8s double %.2f ulp, float %.2f ulp\n", #fn, d, worst); } while (0)

#define same(a, b) (memcmp(&(a), &(b), sizeof(a)) == 0 || (isnan(a) && isnan(b)))
static long double big(void)
{
    int k = (int)(rnd() * 8);
    long double v = ldexpl(rnd() * 2 - 1 + ldexpl(rnd(), -53) + ldexpl(rnd(), -100), (int)(rnd() * 60) - 30);
    return k == 0 ? (long double)(float)v : k == 1 ? (long double)(double)v : k == 2 ? (long double)sp[(int)(rnd() * NSP)] : k == 3 ? -(long double)sp[(int)(rnd() * NSP)] : v;
}
#define EQ(T, name, mine, ref, ...) do { T a = mine, b = ref; if (!same(a, b)) { if (bad++ < 40) printf("BAD %s %La %La %La: %La want %La\n", name, x, y, z, (long double)a, (long double)b); } } while (0)

static void exact(void)     // 誤差のない関数: glibc と 1 ビットも違わない
{
    for (int i = 0; i < 2000000; i++) {
        long double x = big(), y = i % 5 ? big() : x, z = i % 7 ? big() : -x * y;
        if (i % 11 == 0) y = -x;
        if (i % 13 == 0) y = nextafterl(x, 2);
        double dx = (double)x, dy = (double)y, dz = (double)z;
        float fx = (float)x, fy = (float)y;
#define E1(fn) EQ(double, #fn, my_##fn(dx), fn(dx)); EQ(float, #fn "f", my_##fn##f(fx), fn##f(fx)); EQ(long double, #fn "l", my_##fn##l(x), fn##l(x))
#define E2(fn) EQ(double, #fn, my_##fn(dx, dy), fn(dx, dy)); EQ(float, #fn "f", my_##fn##f(fx, fy), fn##f(fx, fy)); EQ(long double, #fn "l", my_##fn##l(x, y), fn##l(x, y))
        E1(roundeven); E1(nextup); E1(nextdown);
        E2(fmaximum); E2(fminimum); E2(fmaximum_mag); E2(fminimum_mag);
        E2(fmaximum_num); E2(fminimum_num); E2(fmaximum_mag_num); E2(fminimum_mag_num);
        if (my_llogb(dx) != llogb(dx) || my_llogbl(x) != llogbl(x) || my_llogbf(fx) != llogbf(fx)) { if (bad++ < 40) printf("BAD llogb %La\n", x); }
        if (my_totalorder(&dx, &dy) != totalorder(&dx, &dy) || my_totalorderl(&x, &y) != totalorderl(&x, &y) || my_totalordermagf(&fx, &fy) != totalordermagf(&fx, &fy)) { if (bad++ < 40) printf("BAD totalorder %La %La\n", x, y); }
        EQ(float, "fadd", my_fadd(dx, dy), fadd(dx, dy)); EQ(float, "fsub", my_fsub(dx, dy), fsub(dx, dy));
        EQ(float, "fmul", my_fmul(dx, dy), fmul(dx, dy)); EQ(float, "fdiv", my_fdiv(dx, dy), fdiv(dx, dy));
        EQ(float, "fsqrt", my_fsqrt(dx), fsqrt(dx)); EQ(float, "ffma", my_ffma(dx, dy, dz), ffma(dx, dy, dz));
        EQ(float, "faddl", my_faddl(x, y), faddl(x, y)); EQ(float, "fmull", my_fmull(x, y), fmull(x, y));
        EQ(float, "fdivl", my_fdivl(x, y), fdivl(x, y)); EQ(float, "ffmal", my_ffmal(x, y, z), ffmal(x, y, z));
        EQ(double, "daddl", my_daddl(x, y), daddl(x, y)); EQ(double, "dsubl", my_dsubl(x, y), dsubl(x, y));
        EQ(double, "dmull", my_dmull(x, y), dmull(x, y)); EQ(double, "ddivl", my_ddivl(x, y), ddivl(x, y));
        EQ(double, "dsqrtl", my_dsqrtl(x), dsqrtl(x)); EQ(double, "dfmal", my_dfmal(x, y, z), dfmal(x, y, z));
        // fromfp: glibc 2.41 は intmax_t を返すので、入る値だけを比べる
        int r = (int)(rnd() * 5); unsigned w = (unsigned)(rnd() * 62) + 1;
        feclearexcept(FE_ALL_EXCEPT);
        long long want = fromfp(dx, r, w);
        bool inv = fetestexcept(FE_INVALID);
        double got = my_fromfp(dx, r, w);
        if (isnan(got) != inv || (!inv && (long long)got != want)) { if (bad++ < 40) printf("BAD fromfp %a %d %u: %g want %lld\n", dx, r, w, got, want); }
        feclearexcept(FE_ALL_EXCEPT);
        unsigned long long uw = ufromfpl(x, r, w);
        inv = fetestexcept(FE_INVALID);
        long double lg = my_ufromfpl(x, r, w);
        if (isnan(lg) != inv || (!inv && (unsigned long long)lg != uw)) { if (bad++ < 40) printf("BAD ufromfpl %La %d %u: %Lg want %llu\n", x, r, w, lg, uw); }
    }
    for (double p = 0; p < 1e16; p = p * 3 + 1) {
        double a, b; float fa, fb; long double la, lb;
        if (my_setpayload(&a, p) != setpayload(&b, p) || memcmp(&a, &b, 8) || my_getpayload(&a) != getpayload(&b) ||
            my_setpayloadsigf(&fa, (float)p) != setpayloadsigf(&fb, (float)p) || memcmp(&fa, &fb, 4) ||
            my_setpayloadl(&la, p) != setpayloadl(&lb, p) || memcmp(&la, &lb, 16)) { bad++; printf("BAD payload %g\n", p); }
    }
}

static void dump(void)      // mpmath で調べるもの
{
#define D(fn) for (int i = 0; i < 3000; i++) { long double x = input(i, 50) * (1 + 0x1p-70L * (i % 7)); if (isfinite(x)) printf("%s l %La 0 %La\n", #fn, x, my_##fn##l(x)); }
    D(sinpi) D(cospi) D(tanpi) D(asinpi) D(acospi) D(atanpi) D(exp2m1) D(exp10m1) D(log2p1) D(log10p1) D(rsqrt)
#define P(fn, nn) for (int i = 0; i < 4000; i++) { double x = input(i, 20); long long n = nn; if (!isfinite(x)) continue; \
    printf("%s d %a %lld %a\n", #fn, x, n, my_##fn(x, n)); printf("%s f %a %lld %a\n", #fn, (float)x, n, my_##fn##f((float)x, n)); printf("%s l %a %lld %La\n", #fn, x, n, my_##fn##l(x, n)); }
    P(pown, (long long)((rnd() * 2 - 1) * 60)) P(rootn, (long long)((rnd() * 2 - 1) * 40)) P(compoundn, (long long)((rnd() * 2 - 1) * 500))
    long long h[] = {(1LL << 53) + 1, -(1LL << 53) - 1, (1LL << 62) + 1, 9223372036854775807LL, -9223372036854775807LL - 1, 16777217};
    for (int i = 0; i < 6; i++) for (int k = -3; k <= 3; k++) {
        double b = k * 0x1p-52, x = -(1 + b);
        printf("pown d %a %lld %a\n", x, h[i], my_pown(x, h[i])); printf("compoundn d %a %lld %a\n", b / 1024, h[i], my_compoundn(b / 1024, h[i]));
        printf("pown f %a %lld %a\n", (float)(1 + k * 0x1p-23), h[i], my_pownf((float)(1 + k * 0x1p-23), h[i]));
    }
}

int main(int argc, char **argv)
{
    const char *part = argc > 1 ? argv[1] : "";
    if (!strcmp(part, "dump")) { dump(); return 0; }
    if (!strcmp(part, "exact")) { exact(); printf("%s: math23 exact (%d)\n", bad ? "NG" : "ok", bad); return bad != 0; }
    N1(sinpi, 1000); N1(cospi, 1000); N1(tanpi, 1000); N1(asinpi, 1); N1(acospi, 1); N1(atanpi, 1e6);
    N1(exp2m1, 1000); N1(exp10m1, 300); N1(log2p1, 1e6); N1(log10p1, 1e6); N1(logp1, 1e6);
    // powr・rsqrt・rootn などの特別な値（C23 の F.10。glibc 2.41 にない）
    struct { const char *n; double g, w; } t[] = {
        {"powr 0 0", my_powr(0, 0), NAN}, {"powr inf 0", my_powr(INFINITY, 0), NAN}, {"powr 1 inf", my_powr(1, INFINITY), NAN},
        {"powr -1 2", my_powr(-1, 2), NAN}, {"powr -0 -1", my_powr(-0.0, -1), INFINITY}, {"powr 2 3", my_powr(2, 3), 8},
        {"powr nan 0", my_powr(NAN, 0), NAN}, {"pown nan 0", my_pown(NAN, 0), 1}, {"pown -0 -3", my_pown(-0.0, -3), -INFINITY},
        {"pown -0 3", my_pown(-0.0, 3), -0.0}, {"pown -2 2", my_pown(-2, 2), 4}, {"rootn -8 3", my_rootn(-8, 3), -2},
        {"rootn -8 2", my_rootn(-8, 2), NAN}, {"rootn 8 0", my_rootn(8, 0), NAN}, {"rootn -0 5", my_rootn(-0.0, 5), -0.0},
        {"rootn -0 4", my_rootn(-0.0, 4), 0}, {"rootn -0 -3", my_rootn(-0.0, -3), -INFINITY}, {"rootn -0 -2", my_rootn(-0.0, -2), INFINITY},
        {"rootn inf -2", my_rootn(INFINITY, -2), 0}, {"rootn -inf 3", my_rootn(-INFINITY, 3), -INFINITY}, {"rootn 1024 10", my_rootn(1024, 10), 2},
        {"compoundn -2 1", my_compoundn(-2, 1), NAN}, {"compoundn -1 -1", my_compoundn(-1, -1), INFINITY}, {"compoundn -1 2", my_compoundn(-1, 2), 0},
        {"compoundn nan 0", my_compoundn(NAN, 0), 1}, {"compoundn inf -1", my_compoundn(INFINITY, -1), 0},
        {"rsqrt 0", my_rsqrt(0), INFINITY}, {"rsqrt -0", my_rsqrt(-0.0), -INFINITY}, {"rsqrt inf", my_rsqrt(INFINITY), 0}, {"rsqrt -1", my_rsqrt(-1), NAN}};
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (!same(t[i].g, t[i].w)) { printf("BAD %s: %g want %g\n", t[i].n, t[i].g, t[i].w); bad++; }
    printf("%s: math23 (%d)\n", bad ? "NG" : "ok", bad);
    return bad != 0;
}
