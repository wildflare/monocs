// cc/rt/complex.c（CX_NAME で my_ を付けてコンパイルしたもの）と libgcc の __mulXc3・__divXc3 を
// ビットで比べる。乱数（いろいろな大きさ・符号）と特別な値（0・-0・inf・NaN・最小・最大・非正規化数）
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define D(T, N) T _Complex N(T, T, T, T); T _Complex my_##N(T, T, T, T);
D(float, __mulsc3) D(float, __divsc3) D(double, __muldc3) D(double, __divdc3)
D(long double, __multc3) D(long double, __divtc3)

static uint64_t st = 88172645463325252ULL;
static uint64_t rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return st; }

static double sp_d[] = {0.0, -0.0, 1.0, -1.0, 0.5, 3.0, 1e300, -1e300, 1e-300, 4.9e-324, -4.9e-324,
                        2.2250738585072014e-308, 1.7976931348623157e308, -1.7976931348623157e308,
                        INFINITY, -INFINITY, NAN, -NAN,
                        1e-160, 1e160, 3e-310};
#define NSP (int)(sizeof sp_d / sizeof sp_d[0])

static double pick_d(void) {
  uint64_t r = rnd();
  if (r % 4 == 0)
    return sp_d[(r >> 8) % NSP];
  if (r % 4 == 1) {
    double v; uint64_t b = rnd(); memcpy(&v, &b, 8); return v;
  }
  // 大きさをそろえた値（打ち消し合いが起きやすい）
  double v = (double)(int64_t)(rnd() >> 11) / (double)(1ULL << 40);
  return (r & 256) ? -v : v;
}

static long fails;
#define CMP(T, N, n)                                                             \
  {                                                                             \
    T _Complex g = N(a, b, c, d), m = my_##N(a, b, c, d);                       \
    if (memcmp(&g, &m, sizeof g) && !(__real__ g != __real__ g && __real__ m != __real__ m && \
                                      __imag__ g != __imag__ g && __imag__ m != __imag__ m)) { \
      if (fails++ < 20)                                                         \
        printf(#N " %a %a %a %a: libgcc %La %La mine %La %La\n", (double)a, (double)b, (double)c, \
               (double)d, (long double)__real__ g, (long double)__imag__ g,     \
               (long double)__real__ m, (long double)__imag__ m);              \
    }                                                                           \
  }

int main(int argc, char **argv) {
  long n = argc > 1 ? atol(argv[1]) : 2000000;
  for (long i = 0; i < n; i++) {
    double a = pick_d(), b = pick_d(), c = pick_d(), d = pick_d();
    CMP(double, __muldc3, i) CMP(double, __divdc3, i)
    {
      float a2 = a, b2 = b, c2 = c, d2 = d;
      if (rnd() & 1) { a2 = (float)(a * 1e-280); }
      float fa = a2, fb = b2, fc = c2, fd = d2;
      {
        float a = fa, b = fb, c = fc, d = fd;
        CMP(float, __mulsc3, i) CMP(float, __divsc3, i)
      }
    }
    {
      long double la = a, lb = b, lc = c, ld = d;
      if (i % 3 == 0) { la *= 0x1p9000L; lc *= 0x1p-9000L; }
      if (i % 5 == 0) { lb += 0x1p-80L * a; ld += 0x1p-90L * c; }
      long double a = la, b = lb, c = lc, d = ld;
      if (i % 7 == 0)
        CMP(long double, __multc3, i)
      if (i % 7 == 1)
        CMP(long double, __divtc3, i)
    }
  }
  printf("%ld mismatches in %ld rounds\n", fails, n);
  return fails != 0;
}
