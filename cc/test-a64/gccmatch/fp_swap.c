// 小数の値を入れ替えながら回るループ（2026-12-29。輪になった写しの一時的な値が整数の扱いになり、コンパイルできなかった）
#include <stdio.h>

__attribute__((noinline)) double swap2(double a, double b, int n) {
  while (n--) { double t = a; a = b; b = t; }
  return a * 10 + b;
}

__attribute__((noinline)) float rotate3(float a, float b, float c, int n) {
  for (int i = 0; i < n; i++) { float t = a; a = b; b = c; c = t; }
  return a * 100 + b * 10 + c;
}

__attribute__((noinline)) double mixed(double a, long x, double b, long y, int n) {
  for (int i = 0; i < n; i++) { double t = a; a = b; b = t; long u = x; x = y; y = u; }
  return a + b * 0.5 + (double)(x * 100 + y);
}

int main(void) {
  for (int n = 0; n < 5; n++)
    printf("%g %g %g\n", swap2(1, 2, n), rotate3(1, 2, 3, n), mixed(1.5, 3, 2.5, 4, n));
}
