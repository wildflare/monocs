// 複素数の引数・戻り値・可変長引数を、GCC と slimcc でコンパイルしたものの間で呼び合う（abi_main.c と）
#include <stdarg.h>
#include <stdio.h>

float _Complex lib_f(float _Complex a, float x, float _Complex b) { return a * x + b; }
double _Complex lib_d(int n, double _Complex a, double _Complex b, double _Complex c,
                      double _Complex d, double _Complex e) {
  return n * (a + b) - c + d * 1.0i + e;   // 5 つ目はレジスタに入りきらずスタックへ
}
long double _Complex lib_l(long double _Complex a, long double _Complex b) { return a * b; }
double _Complex lib_v(int n, ...) {
  va_list ap;
  va_start(ap, n);
  double _Complex s = 0;
  for (int i = 0; i < n; i++) {
    s += va_arg(ap, double _Complex);
    s += va_arg(ap, float _Complex);
    s += va_arg(ap, long double _Complex);
  }
  va_end(ap);
  return s;
}
struct WithC { char c; double _Complex z; float _Complex f; };
struct WithC lib_s(struct WithC w) { w.z *= 2; w.f += 1.0if; w.c++; return w; }
