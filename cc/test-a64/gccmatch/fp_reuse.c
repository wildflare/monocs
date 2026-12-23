// 浮動小数点: 同じ計算をまとめる（丸めモードを変える呼び出しをまたがない）、2 のべき乗の割り算、待ちを埋める並べ替え（2026-12-23）
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#pragma STDC FENV_ACCESS ON
#define NI __attribute__((noinline))
static unsigned long bits(double d) { unsigned long u; memcpy(&u, &d, 8); return u; }
static unsigned fbits(float d) { unsigned u; memcpy(&u, &d, 4); return u; }
static NI void mode(int m) { fesetround(m); }
// 間に fesetround がある: まとめてはいけない
static NI void across(double a, double b, double *r) { r[0] = a / b; mode(FE_UPWARD); r[1] = a / b; mode(FE_DOWNWARD); r[2] = a / b; mode(FE_TONEAREST); r[3] = a / b; }
static NI double branch(double a, double b, int k) { double x = a / b; if (k) mode(FE_UPWARD); double y = a / b; mode(FE_TONEAREST); return y - x; }
// ループの戻りで変わる
static NI int loop(double a, double b) { static const int m[] = {FE_UPWARD, FE_DOWNWARD, FE_TONEAREST}; int n = 0; double p = a / b; for (int i = 0; i < 3; i++) { double x = a / b; n = n * 4 + (x > p) + 2 * (x < p); mode(m[i]); } return n; }
// 合流: 前の回の終わりに変わる
static NI int merge(double x, double k) { int n = 0; double s = x * k; for (int i = 0; i < 4; i++) { double t = x * k; n = n * 4 + (t != s) + 2 * (t > s); s = x * k; if (i & 1) mode(FE_TONEAREST); else mode(FE_UPWARD); } mode(FE_TONEAREST); return n; }
static NI int mandel(double cr, double ci) { double zr = 0, zi = 0; int i = 0; while (i < 100 && zr * zr + zi * zi < 4) { double t = zr * zr - zi * zi + cr; zi = 2 * zr * zi + ci; zr = t; i++; } return i; }
static NI double tri(const double *a, int n) { double x = 0, y = 1; for (int i = 0; i < n; i++) { double p = a[i] * a[i], q = a[i] * y; x += p / (1 + p) - q; y = q * 0.5 + p; if (y > 8) y = p / (1 + p); } return x + y; }
static NI double d32(double x) { return x / 32; }
static NI double dm(double x) { return x / -0x1p-1000; }
static NI double dhuge(double x) { return x / 0x1p1023; }      // 逆数が非正規化数: 割り算のまま
static NI double dtiny(double x) { return x / 0x1p-1022; }
static NI float f8(float x) { return x / 8; }
static NI float f3(float x) { return x / 3; }
static NI void arr(float *p, double *q, int n) { for (int i = 0; i < n; i++) p[i] /= 64; for (int i = 0; i < n; i++) q[i] = q[i] / 0.25 + 1; }
// 書き込みと読み出しの順（同じ配列かもしれない）
static NI void alias(double *a, double *b, int n) { for (int i = 0; i < n; i++) { double x = a[i] * 0.5, y = b[i] * 0.25; a[i] = x + y; b[i] = b[i] * 0.125 - y; a[i + 1] = a[i + 1] / 3 + b[i]; b[i + 2] = sqrt(fabs(a[i])) + a[i + 1]; } }
// 左右を入れ替えてよいのは掛け算・足し算だけ
static NI double comm(double a, double b) { double x = a - b, y = b - a, z = a / b, w = b / a, u = a * b, v = b * a; return x * 2 + y * 8 + z * 32 + w * 128 + u - v; }
static NI double dneg(double x) { return x / -0x1p1023; }     // 逆数は非正規化数（0 にしてはいけない）
// となりへの書き込みを stp にまとめる: 間に、土台のレジスタの書き換え・ほかの番地への書き込み・またぐ読み出し
typedef struct N { struct N *next; long v; int a, b, c, d; } N;
static NI void walk(N *p, int k) { while (p) { p->a = k; p->b = k + 1; N *q = p->next; p->c = k; p = q; if (p) p->d = k++; } }
static NI N *step(N *p, int x, int y) { p->a = x; p = p->next; p->b = y; return p; }
static NI void other(int *p, int *q, int x, int y, int z) { p[0] = x; q[0] = y; p[1] = z; }
static NI void other2(long *p, long *q, long x, long y, long z) { p[1] = x; q[0] = y; p[0] = z; }
typedef union { int i[2]; long l; } U;
static NI long over(U *p, int x, int y) { p->i[0] = x; long r = p->l; p->i[1] = y; return r; }
static NI long over2(U *p, int x, int y) { p[1].i[1] = x; long r = p[1].l; p[1].i[0] = y; return r; }
static NI void ends(long *p, long x, long y) { p[63] = x; p[64] = y; p[-64] = y; p[-63] = x; p[-66] = x; p[-65] = y; }
static void pairs(void) {
  N n[4] = {{n + 1}, {n + 2}, {n + 3}, {0}};
  walk(n, 5);
  printf("%ld\n", (long)(step(n + 1, 77, 88) - n));
  for (int i = 0; i < 4; i++) printf("%d %d %d %d\n", n[i].a, n[i].b, n[i].c, n[i].d);
  int a[4]; long b[4], c[140] = {0}; U u[2] = {{{1, 2}}, {{3, 4}}};
  for (int o = 0; o < 3; o++) {
    memset(a, 0, sizeof a); memset(b, 0, sizeof b);
    other(a, a + o, 1, 2, 3); other2(b, b + o, 1, 2, 3);
    printf("%d %d %d %ld %ld %ld\n", a[0], a[1], a[2], b[0], b[1], b[2]);
    printf("%lx", over(u, 5 + o, 6)); printf(" %lx\n", over2(u, 5 + o, 6));
  }
  ends(c + 70, 1, 2);
  for (int i = 0; i < 140; i++) if (c[i]) printf("%d:%ld ", i, c[i]);
  printf("\n%g %016lx %016lx\n", comm(3, 4), bits(dneg(1e300)), bits(dneg(-0x1p1000)));
}
int main(void) {
  pairs();
  double r[4];
  across(1, 3, r);
  for (int i = 0; i < 4; i++) printf("%016lx\n", bits(r[i]));
  printf("%016lx %016lx %d %d\n", bits(branch(1, 3, 1)), bits(branch(1, 3, 0)), loop(1, 3), merge(0.1, 0.7));
  int s = 0;
  for (int y = -10; y < 10; y++) for (int x = -20; x < 10; x++) s = s * 31 + mandel(x / 10.0, y / 10.0);
  printf("%d\n", s);
  double a[40], b[40]; float f[40];
  for (int i = 0; i < 40; i++) { a[i] = i * 0.25 - 3; b[i] = 7 - i * 0.5; f[i] = i * 1.25f - 9; }
  printf("%.6g\n", tri(a, 40));
  static const double v[] = {0, -0.0, 1, -3.5, DBL_MIN, DBL_MIN / 3, 0x1p-1074, DBL_MAX, INFINITY, 1e300, 1e-310};
  for (int i = 0; i < 11; i++) printf("%016lx %016lx %016lx %016lx %08x %08x\n", bits(d32(v[i])), bits(dm(v[i])), bits(dhuge(v[i])), bits(dtiny(v[i])), fbits(f8((float)v[i])), fbits(f3((float)v[i])));
  printf("%d %08x\n", isnan(d32(NAN)), fbits(f8(0x1p-149f)));
  arr(f, b, 37);
  for (int i = 0; i < 40; i++) printf("%08x %016lx\n", fbits(f[i]), bits(b[i]));
  for (int i = 0; i < 40; i++) { a[i] = i * 0.25 - 3; b[i] = 7 - i * 0.5; }
  alias(a, b, 30); alias(a, a + 1, 30); alias(b + 2, b, 30);
  for (int i = 0; i < 40; i++) printf("%.5g %.5g\n", a[i], b[i]);
}
