// 二乗の和（積和命令になる）の sqrt は errno の確かめを省く。負になりうる引数では errno を設定する（2026-12-22）
#include <errno.h>
#include <math.h>
#include <stdio.h>
__attribute__((noinline)) double len3(double x, double y, double z) { return sqrt(x * x + y * y + z * z); }
__attribute__((noinline)) double sum_neg(double x, double c) { return sqrt(x * x + c); }        // c が負かもしれない
__attribute__((noinline)) double mul_neg(double x, double y, double z) { return sqrt(z * z + x * y); }
__attribute__((noinline)) double diff(double x, double y) { return sqrt(x * x - y * y); }
__attribute__((noinline)) float lenf(float x, float y) { return sqrtf(x * x + y * y); }
typedef struct { double x, y, vx, vy, m; } P;
__attribute__((noinline)) void step(P *p, int n) {      // 確かめがなくなると、p[i] の読み出しがループの外に出る
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) {
      double dx = p[i].x - p[j].x, dy = p[i].y - p[j].y, d = sqrt(dx * dx + dy * dy + 1);
      p[i].vx -= dx * p[j].m / d; p[i].vy -= dy * p[j].m / d;
      p[j].x += 1.0 / 64; p[j].vx += dx * p[i].m / d;
    }
}
static void show(const char *s, double v) { printf("%s %s errno %d\n", s, isnan(v) ? "nan" : v > 1e300 ? "inf" : "ok", errno); errno = 0; }
int main(void) {
  errno = 0;
  show("len3", len3(-1, 2, -3)); show("len3 nan", len3(NAN, 1, 2)); show("len3 inf", len3(INFINITY, 1, 2));
  show("sum_neg", sum_neg(1, -4)); show("sum_neg ok", sum_neg(1, 4)); show("mul_neg", mul_neg(-3, 3, 1));
  show("diff", diff(1, 2)); show("lenf", lenf(-3, 4));
  printf("%.6f %.6f\n", len3(1, 2, 3), lenf(3, 4));
  P p[4] = {{0, 0, 0, 0, 1}, {1, 2, 0, 0, 2}, {-3, 1, 0, 0, 3}, {2, -2, 0, 0, 4}};
  for (int k = 0; k < 20; k++) step(p, 4);
  for (int k = 0; k < 4; k++) printf("%.8f %.8f %.8f\n", p[k].x, p[k].vx, p[k].vy);
  return 0;
}
