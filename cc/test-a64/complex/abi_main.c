#include <stdio.h>
float _Complex lib_f(float _Complex a, float x, float _Complex b);
double _Complex lib_d(int n, double _Complex a, double _Complex b, double _Complex c,
                      double _Complex d, double _Complex e);
long double _Complex lib_l(long double _Complex a, long double _Complex b);
double _Complex lib_v(int n, ...);
struct WithC { char c; double _Complex z; float _Complex f; };
struct WithC lib_s(struct WithC w);

int main(void) {
  float _Complex f = lib_f(1.0f + 2.0if, 3.0f, 0.5f - 0.25if);
  printf("f %a %a\n", __real__ f, __imag__ f);
  double _Complex d = lib_d(2, 1 + 1i, 2 - 3i, 0.5i, 4, -1 - 1i);
  printf("d %a %a\n", __real__ d, __imag__ d);
  long double _Complex l = lib_l(1.5L + 2.0Li, 3.0L - 0.5Li);
  printf("l %La %La\n", __real__ l, __imag__ l);
  double _Complex v = lib_v(2, 1.0 + 2.0i, 3.0f + 4.0if, 5.0L + 6.0Li, 7.0 + 8.0i, 9.0f + 10.0if,
                            11.0L + 12.0Li);
  printf("v %a %a\n", __real__ v, __imag__ v);
  struct WithC w = lib_s((struct WithC){'a', 1 + 2i, 3 + 4i});
  printf("s %c %a %a %a %a\n", w.c, __real__ w.z, __imag__ w.z, __real__ w.f, __imag__ w.f);
  return 0;
}
