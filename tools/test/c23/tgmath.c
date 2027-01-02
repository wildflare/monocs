// <tgmath.h>: どのマクロも、型の組み合わせごとに、選ばれる型（結果の型）と値が Linux（GCC・glibc）と同じか
#include <stdio.h>
#include <tgmath.h>

#define TY(x) _Generic((x), float: "f", double: "d", long double: "l", float _Complex: "cf", double _Complex: "cd", \
    long double _Complex: "cl", int: "i", long: "long", long long: "llong", default: "?")
#define P(e) printf("%s %s %.5g %.5g\n", #e, TY(e), (double)__real__(e), (double)__imag__(e))
#define R1(f) P(f(0.3f)); P(f(0.3)); P(f(0.3L)); P(f(1)); P(f((char)1))
#define C1(f) R1(f); P(f(z)); P(f(zf)); P(f(zl))
#define R2(f) P(f(1.5f, 0.7f)); P(f(1.5f, 0.7)); P(f(1.5, 0.7L)); P(f(3, 2)); P(f(1.5f, 2)); P(f(2L, 0.7L))

int main(void)
{
    float _Complex zf = 0.5f + 0.25f * I;
    double _Complex z = 0.5 + 0.25 * I;
    long double _Complex zl = 0.5L + 0.25L * I;
    int e, q;
    float a = 9;
    C1(acos);
    C1(asin);
    C1(atan);
    C1(asinh);
    P(atanh(0.3f)); P(atanh(0.3)); P(atanh(0.3L)); P(atanh(0)); P(atanh(z)); P(atanh(zf));
    C1(cos);
    C1(sin);
    C1(tan);
    C1(cosh);
    C1(sinh);
    C1(tanh);
    C1(exp);
    C1(log);
    C1(sqrt);
    C1(fabs);
    C1(carg);
    C1(cimag);
    C1(creal);
    C1(conj);
    C1(cproj);
    R1(cbrt);
    R1(ceil);
    R1(erf);
    R1(erfc);
    R1(exp2);
    R1(expm1);
    R1(floor);
    R1(ilogb);
    R1(lgamma);
    R1(llrint);
    R1(llround);
    R1(log10);
    R1(log1p);
    R1(log2);
    R1(logb);
    R1(lrint);
    R1(lround);
    R1(nearbyint);
    R1(rint);
    R1(round);
    R1(tgamma);
    R1(trunc);
    R2(atan2);
    R2(copysign);
    R2(fdim);
    R2(fmax);
    R2(fmin);
    R2(fmod);
    R2(hypot);
    R2(nextafter);
    R2(remainder);
    R2(pow);
    R2(nexttoward);
    P(acosh(1.5f)); P(acosh(2)); P(acosh(1.5L)); P(acosh(z));
    P(pow(z, 2)); P(pow(2.0f, zf)); P(pow(zf, 2.0)); P(pow(zl, zf)); P(pow(zf, zf)); P(pow(1.5f, z));
    P(fma(1.5f, 2.0f, 0.5f)); P(fma(1.5f, 2, 0.5f)); P(fma(1.5f, 2.0, 0.5L)); P(fma(1, 2, 3));
    P(remquo(7.5f, 2.0f, &q)); P(remquo(7.5f, 2, &q)); P(remquo(7, 2.0L, &q)); printf("%d\n", q & 7);
    P(frexp(10.0f, &e)); P(frexp(10, &e)); P(frexp(10.0L, &e)); printf("%d\n", e);
    P(ldexp(1.5f, 3)); P(ldexp(3, 3)); P(scalbn(1.5L, 3)); P(scalbln(1.5f, 3L)); P(nexttoward(1.0f, 2.0L));
    printf("%.9g %.9g\n", (double)sqrt(2.0f), sqrt(2.0));            // 本当に float で計算しているか
    printf("%g %s\n", (double)sqrt(sqrt(fabs(fmax(a, 81)))), TY(sqrt(sqrt(sqrt(a)))));       // 入れ子
    printf("%g %g\n", (double)sqrt(a++), (double)a);                 // 引数は 1 回だけ計算する
    printf("%g\n", (sin)(0.0) + (double)(pow)(2, 3));                // かっこで囲めば、もとの関数
}
