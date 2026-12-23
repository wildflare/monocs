// ループのベクトル化: 型の違うメンバーが重なる共用体、変わらない式だけの本体、回数の境目
#include <stdio.h>
#define N 64
union U { int i[N + 8]; unsigned u[N + 8]; float f[N + 8]; };
static union U a, b;
static unsigned h;
static void sum(void) { for (int k = 0; k < N + 8; k += 1) h = h * 31 + a.u[k] + b.u[k] * 7; }
__attribute__((noinline)) static void same(int n) { for (int i = 1; i < n; i++) { a.f[i] = b.f[i] * 0.5f; b.i[i] = a.i[i - 1]; } }
__attribute__((noinline)) static void ptr(union U *p, union U *q, int n) { for (int i = 1; i < n; i++) { p->i[i] = q->i[i] + 3; q->f[i + 1] = p->f[i - 1]; } }
__attribute__((noinline)) static void back(union U *p, int n, int m) { for (int i = 0; i < n; i++) { p->u[i + m] = p->u[i] ^ 5u; p->f[i] = p->f[i + m]; } }
__attribute__((noinline)) static void fill(union U *p, float x, float y, int n) { for (int i = 0; i < n; i++) p->f[i] = x * y + 1.5f; }
__attribute__((noinline)) static void neg0(float *p, const float *x, const float *y, const float *z, int n) { for (int i = 0; i < n; i++) p[i] = x[i] * y[i] - z[i]; }
int main(void) {
  static const int cnt[] = {0, 1, 7, 8, 9, 15, 16, 17, 40, 62};
  for (int c = 0; c < 10; c++) {
    for (int k = 0; k < N + 8; k += 1) { a.f[k] = k * 0.25f; b.f[k] = 3 - k; }
    void (*volatile f1)(int) = same;
    f1(cnt[c]); sum();
    void (*volatile f2)(union U *, union U *, int) = ptr;
    f2(&a, &b, cnt[c]); sum();
    f2(&a, &a, cnt[c]); sum();
    void (*volatile f3)(union U *, int, int) = back;
    for (int m = 0; m < 10; m++) { f3(&b, cnt[c], m); sum(); }
    void (*volatile f4)(union U *, float, float, int) = fill;
    f4(&a, 0.1f, 3, cnt[c]); sum();
    printf("%d %08x\n", cnt[c], h);
  }
  float x[16], y[16], z[16], p[16];
  for (int k = 0; k < 16; k += 1) x[k] = k - 8, y[k] = 0.5f, z[k] = (k - 8) * 0.5f;   // 差がちょうど 0: +0 になる
  void (*volatile f5)(float *, const float *, const float *, const float *, int) = neg0;
  f5(p, x, y, z, 16);
  for (int k = 0; k < 16; k += 1) printf("%x ", ((union U *)p)->u[k] >> 28);
  printf("\n");
}
