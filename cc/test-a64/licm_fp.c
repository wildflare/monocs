// 浮動小数点の計算をループの外へ（ir_licm の ir_licm_fp_op）・1.0 の掛け算と定数の積（ir_simplify_fmul）・ループを持つ static の
// 関数の 1 か所だけの展開（ir_inline_limit）・構造体の配列の番地（ir_strength の SHL）。2026-12-23
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#define N __attribute__((noinline))

N static float row(float *p, int n, float y, float d) {
  float s = 0;
  for (int i = 0; i < n; i++) s += p[i] * (y / d);
  return s;
}
// 通らないかもしれない計算は動かさない（例外の印）
N static float cond(float *p, int n, float y, float d) {
  float s = 0;
  for (int i = 0; i < n; i++) if (p[i] > 100) s += y / d; else s += 1;
  return s;
}
N static double early(double *p, int n, double y, double d) {
  double s = 0;
  for (int i = 0; i < n; i++) { if (p[i] < 0) break; s += y / d; }
  return s;
}
N static float conv(float *p, int n, int k) {
  float s = 0;
  for (int i = 0; i < n; i++) s += p[i] * (float)k + (double)k;
  return s;
}
// ループの中で丸めモードを変える
N static double modes(double y, double d) {
  static const int m[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
  double s = 0;
  for (int i = 0; i < 4; i++) { fesetround(m[i]); s = s * 3 + (y / d - 0.1); }
  fesetround(FE_TONEAREST);
  return s;
}
static float mulk(float x, float k, float z) { return x * k * z; }
N static void ones(float x) {
  printf("%a %a %a %a %a\n", mulk(x, 1, 1), mulk(x, 1.5f, 2), mulk(3, 1, x), mulk(0.1f, 0.1f, x), mulk(1e30f, 1e30f, x));
  printf("%a %a\n", (double)x * 1.0, 1.0 * (double)x);
}
typedef struct { float x, y, z, r; int id; float pad[3]; } Ball;     // 32 バイト
static Ball bs[5];
static int near(float px, float py, float *best) {
  int id = -1;
  for (int i = 0; i < 5; i++) {
    float dx = bs[i].x - px, dy = bs[i].y - py, d = dx * dx + dy * dy - bs[i].r;
    if (d < *best) { *best = d; id = bs[i].id; }
  }
  return id;
}
N static long rays(void) {
  long s = 0;
  for (int y = 0; y < 9; y++)
    for (int x = 0; x < 9; x++) { float b = 50; s = s * 7 + near(x, y, &b); s += (long)(b * 8); }
  return s;
}
static long twice(int *p, int n) { long s = 0; for (int i = 0; i < n; i++) s = s * 5 + (p[i] ^ i); return s; }
N static long use2(int *p, int m) {
  long a = 0;
  for (int i = 1; i < m; i++) a += twice(p, i);
  for (int i = 1; i < m; i++) a ^= twice(p + 1, i - 1);
  return a + twice(p, 3);
}
typedef struct { long a, b; } Pair;
N static long pairs(Pair *p, int from, int to) {
  long s = 0;
  for (int i = from; i < to; i++) { s += p[i].a * 3 - p[i].b; p[i + 1].b ^= s; }
  for (int i = to - 1; i >= from; i -= 2) s = s * 3 + p[i].b;
  return s;
}

#define FL(e) (feclearexcept(FE_ALL_EXCEPT), (void)(e), fetestexcept(FE_DIVBYZERO | FE_INVALID | FE_OVERFLOW) != 0)
int main(void) {
  float p[] = {1, 2.5f, -3, 1e10f, 0.1f, 7};
  double q[] = {1, 2, -1, 4};
  volatile float r;
  volatile double rd;
  for (int n = 0; n < 6; n++) {
    int f1 = FL(r = row(p, n, 1, 0)), f2 = FL(r = cond(p, n, 1, 0)), f3 = FL(rd = early(q + 2, n > 2 ? 2 : n, 1, 0));
    printf("%d%d%d %a %a %a %a\n", f1, f2, f3, row(p, n, 1, 3), cond(p, n, 2, 7), early(q, n > 4 ? 4 : n, 1, 3), conv(p, n, 16777217));
  }
  printf("%a %a\n", modes(1, 3), modes(-2, 7));
  ones(0.3f); ones(-0.0f); ones(INFINITY); ones(1e-44f);
  for (int i = 0; i < 5; i++) bs[i] = (Ball){i * 2, 8 - i, 0, i * 0.25f, i * 11};
  printf("%ld\n", rays());
  int v[12]; Pair w[12];
  for (int i = 0; i < 12; i++) v[i] = i * 77 % 13, w[i] = (Pair){i * 5, 100 - i * i};
  printf("%ld %ld %ld\n", use2(v, 9), pairs(w, 2, 9), pairs(w, 5, 5));
  return 0;
}
