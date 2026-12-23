// ループの中で変わらない値だけの積和（足す側が、置き換わった合流だった。内部エラーになっていた）
#include <stdio.h>
__attribute__((noinline)) static void f1(float *p, unsigned long n, float a, float b) { for (unsigned long i = 0; i < n; ++i) p[i] = a * a - b; }
__attribute__((noinline)) static void f2(double *p, unsigned n, double a, double b) { unsigned i = 0; while (i < n) { p[i * 2] = b + a * b; i += 1; } }
__attribute__((noinline)) static double f3(const double *p, unsigned long n, double a, double b) { double s = 0; for (unsigned long i = 0; i < n; ++i) { if (p[i] > a) s += p[i] * a; s = s * b + a; } return s; }
int main(void) {
  float x[9] = {0};
  double y[20] = {0};
  f1(x, 7, 1.5f, 0.25f);
  f2(y, 9, 0.5, 3);
  for (int i = 0; i < 9; i += 1) printf("%g %g\n", x[i], y[i * 2]);
  printf("%.12g\n", f3(y, 17, 0.75, 0.5));
}
