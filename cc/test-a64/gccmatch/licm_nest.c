// 入れ子のループの間に新しく作ったブロックへ計算を出し、それを使う計算を、さらに外（値が決まる前）へ出していた不具合（2026-12-23）
#include <stdio.h>
typedef struct { double x, y; float f, g; int n; double z; } S;
static double lim(double d) { return d != d || d > 1e6 || d < -1e6 ? 1.25 : d; }
__attribute__((noinline)) static double f(double *q, S *s, int n, double a, double b) {
  double c = 1, e = b;
  float g = a;
  int j = 1;
  for (int i = 0; i < n; i++) {
    for (int k = 0; k < 2 && (c - b) < 50; k++) {
      a = lim((((s[i].x - c) + (c - b)) + ((s[i].x - c) * ((s[i].x - c) + (c - b)))));
      if ((s[i].z / 4) > (q[i] + (e * b))) { s[i + 2].z = s[i + 1].x; } else { s[j].f = g; }
    }
    j = (j + 3) & 7;
  }
  return a + b * c + e;
}
int main(void) {
  for (int t = 0; t < 6; t++) {
    S s[16];
    double q[16];
    for (int i = 0; i < 16; i++) {
      s[i] = (S){i * 1.5 - t, i, i, 2, i, (i * 37 + t * 11) % 64 - 30};
      q[i] = (i * 29 + t * 7) % 32 - 16;
    }
    printf("%.6g\n", f(q, s, 5 + t, 1.5 + t, t - 2));
    for (int i = 0; i < 16; i++) printf("%g %g\n", s[i].z, s[i].f);
  }
}
