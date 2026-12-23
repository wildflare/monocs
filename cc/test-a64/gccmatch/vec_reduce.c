// ループのベクトル化: 合計（積を足す・引く）・最大・最小・int と float の変換・ループの変数の値を、1 つずつ
#include <stdio.h>
#define N 70
static int x[N], y[N];
static unsigned u[N], w[N];
static float f[N], g[N];
#define FN(name, decl, body, ret) __attribute__((noinline)) static unsigned name(int n) { decl; for (int i = 0; i < n; i++) { body } return ret; }
FN(r1, unsigned s = 5, s += u[i] * w[i];, s)
FN(r2, unsigned s = 5, s -= u[i] * w[i];, s)
FN(r3, unsigned s = 5, s = s - u[i];, s)
FN(r4, int s = -9, s += x[i] - y[i];, (unsigned)s)
FN(r5, int m = -2147483647 - 1; int k = 2147483647, if (x[i] > m) m = x[i]; if (x[i] < k) k = x[i];, (unsigned)m * 3 + k)
FN(r6, unsigned m = 0; unsigned k = ~0u, m = u[i] >= m ? u[i] : m; k = k < u[i] ? k : u[i];, m * 3 + k)
FN(r7, unsigned s = 0, s += (unsigned)(x[i] < y[i] ? x[i] : y[i]) ^ (unsigned)i;, s)
FN(r8, unsigned s = 0; unsigned a = 0, s += u[i]; a += (unsigned)i * 5; s -= w[i] * u[i];, s * 31 + a)
FN(c1, , f[i] = x[i];, 0)
FN(c2, , f[i] = u[i];, 0)
FN(c3, , x[i] = (int)g[i];, 0)
FN(c4, , u[i] = (unsigned)(g[i] * g[i]);, 0)
FN(c5, , f[i] = i * 0.5f; y[i] = i;, 0)
static unsigned hash(void) {
  unsigned h = 0;
  for (int i = 0; i < N; i += 1) { union { float f; unsigned u; } c = {f[i]}; h = h * 31 + (x[i] ^ y[i] * 3) + u[i] * 7 + w[i] + c.u; }
  return h;
}
int main(void) {
  static unsigned (*const fn[])(int) = {r1, r2, r3, r4, r5, r6, r7, r8, c1, c2, c3, c4, c5};
  static const int cnt[] = {0, 5, 8, 11, 16, 31, 70};
  for (int k = 0; k < 13; k += 1)
    for (int c = 0; c < 7; c += 1) {
      for (int i = 0; i < N; i += 1) {
        u[i] = i * 2654435761u, w[i] = i * 40503u ^ 0x80000001u, x[i] = (int)(u[i] ^ w[i]) >> 3, y[i] = 100 - i * 7777;
        f[i] = 0, g[i] = (i - 30) * 1.37f;
      }
      unsigned r = fn[k](cnt[c]);
      printf("%d %d %08x %08x\n", k, cnt[c], r, hash());
    }
}
