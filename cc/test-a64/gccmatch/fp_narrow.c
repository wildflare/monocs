// double を通すだけの float の計算、定数の計算、固定小数点との変換、ceil・floor など（ir_simplify_fp.c。2026-12-28）
#include <math.h>
#include <stdio.h>
#include <string.h>
#define NI __attribute__((noinline))
static unsigned fb(float d) { unsigned u; memcpy(&u, &d, 4); return u; }
static unsigned long db(double d) { unsigned long u; memcpy(&u, &d, 8); return u; }
static NI float inv(float x) { return 1.0 / x; }
static NI float quarter(float x) { return x / 4.0; }
static NI float nar(float a, float b, int k) { switch (k) { case 0: return (double)a + b; case 1: return (double)a - b; case 2: return (double)a * b; case 3: return (double)a / b; case 4: return a * 0.5 ; case 5: return a * 0.1; case 6: return a + 1.0; default: return 3.0 - b; } }
static NI float keep(float a, float b, double *p) { double q = (double)a / b; *p = q; return q; }
static NI int cmp(float x, float y) {
  int r = 0;
  r = r * 2 + (x < 0.01); r = r * 2 + (x <= 0.01); r = r * 2 + (x > 0.01); r = r * 2 + (x >= 0.01);
  r = r * 2 + (0.01 < x); r = r * 2 + (0.01 <= x); r = r * 2 + (0.01 > x); r = r * 2 + (0.01 >= x);
  r = r * 2 + (x < -0.7); r = r * 2 + (x <= -0.7); r = r * 2 + (x > -0.7); r = r * 2 + (x >= -0.7);
  r = r * 2 + (x == 0.01); r = r * 2 + (x != 0.01); r = r * 2 + (x < 0.0); r = r * 2 + (x == 0.5); r = r * 2 + (x < 1e300); r = r * 2 + (x > -1e300);
  r = r * 2 + ((double)x < (double)y); r = r * 2 + ((double)x == (double)y); r = r * 2 + (x > 1e-50); r = r * 2 + (x < 3.4028235e38);
  return r;
}
static NI long fix(float x, double d, int k) {
  switch (k) { case 0: return (int)(x * 65536.0); case 1: return (int)(x * 0x8000 * 0x10000); case 2: return (int)(d * 0x100000); case 3: return (long)(d * 4294967296.0);
  case 4: return (int)(x * 0x100000 + 0xFFFFF); case 5: return (unsigned)(d * 256); case 6: return (long)(d * 0.5); default: return (short)(2 * x); } }
static NI double unfix(int i, unsigned u, long l, int k) {
  switch (k) { case 0: return i * (1.0 / 0x100000); case 1: return u / 65536.0; case 2: return l * 0x1p-32; case 3: return (float)i / 256; case 4: return (float)(l - 7) * (1.0 / 0x100000);
  case 5: return i / 3.0; case 6: return (float)i * 0.0009765625f; default: return i * 2.0; } }
static NI double rnd(double d, int k) { switch (k) { case 0: return ceil(d); case 1: return floor(d); case 2: return trunc(d); case 3: return round(d); case 4: return rint(d); default: return nearbyint(d); } }
static NI float rndf(float d, int k) { switch (k) { case 0: return ceilf(d); case 1: return floor(d); case 2: return truncf(d); case 3: return round(d); case 4: return rintf(d); default: return ceil(d) - floor(d); } }
static NI long irnd(double d, float f, int k) { switch (k) { case 0: return (int)ceil(d); case 1: return (int)floor(d); case 2: return (int)round(d); case 3: return (int)trunc(d); case 4: return (long)ceil(f); case 5: return (int)floorf(f); case 6: return (int)rint(d); default: return (int)(ceil(f) * 16); } }
static NI double consts(int k) { switch (k) { case 0: return 1.0 / 3.0; case 1: return 0.1 + 0.2; case 2: return 0.1f * 3.0f; case 3: return 1e308 * 10; case 4: return 1.0 / 0.0; case 5: return 1e-300 * 1e-300; case 6: return 3.14159265358979 / 180; default: return 2.5f - 1.25; } }
int main(void) {
  static const float v[] = {0, -0.0f, 1, -1, 0.5f, 1.5f, 2.5f, -2.5f, 0.01f, 0.00999999977f, 0.0100000007f, -0.7f, -0.69999999f, -0.70000005f, 3, 7, 1e-40f, 1e-45f, 3.4028235e38f, 1e30f, 123.456f, -99.99f, 1e-20f, INFINITY, -INFINITY, NAN};
  enum { N = sizeof v / sizeof *v };
  unsigned long h = 0;
  for (int i = 0; i < N; i++) {
    printf("%x %x %x\n", fb(inv(v[i])) & (isnan(v[i]) ? 0x7fffffff : ~0u), fb(quarter(v[i])), cmp(v[i], v[(i * 7 + 3) % N]));
    for (int j = 0; j < N; j++) {
      double q;
      float s = keep(v[i], v[j], &q);
      if (s == s) h = h * 31 + fb(s) + db(q);
      for (int k = 0; k < 8; k++) { float r = nar(v[i], v[j], k); h = h * 31 + (r == r ? fb(r) : 1); }
    }
    for (int k = 0; k < 6; k++) { double r = rnd(v[i], k); float g = rndf(v[i], k); printf(" %lx %x", r == r ? db(r) : 1, g == g ? fb(g) : 1); }
    if (v[i] > -1000 && v[i] < 1000) { for (int k = 0; k < 8; k++) printf(" %ld %ld", k == 5 && v[i] < 0 ? 0 : fix(v[i], v[i] * 1.0625, k), irnd(v[i] * 1.0625, v[i], k)); }
    puts("");
  }
  unsigned x = 1;
  for (int i = 0; i < 200000; i++) {
    unsigned a = x = x * 1664525 + 1013904223, b = x = x * 1664525 + 1013904223; float f, g;
    memcpy(&f, &a, 4); memcpy(&g, &b, 4);
    if (f != f || g != g) continue;
    for (int k = 0; k < 8; k++) { float r = nar(f, g, k); h = h * 31 + (r == r ? fb(r) : 1); }
    h = h * 31 + fb(inv(f)) + cmp(f, g) + cmp(0.01f + (int)(b % 9 - 4) * 1e-9f, -0.7f);
    for (int k = 0; k < 8; k++) h = h * 31 + db(unfix(a, b, (long)a << 32 | b, k));
  }
  printf("%lx\n", h);
  for (int k = 0; k < 8; k++) printf("%lx %a\n", db(consts(k)), unfix(-123456789, 4000000000u, -1234567890123456789, k));
}
