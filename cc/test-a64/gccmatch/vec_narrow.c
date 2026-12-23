// ループのベクトル化: 1・2 バイトの要素（画像・音・文字）でよくある形を、1 つずつ
#include <stdio.h>
typedef unsigned char u8;
typedef signed char s8;
typedef unsigned short u16;
typedef short s16;
#define N 100
static u8 a[N], b[N], c[N];
static s8 p[N];
static s16 s[N], t[N];
static u16 u[N];
static int x[N];
static unsigned w[N];
#define FN(name, decl, body, ret) __attribute__((noinline)) static unsigned name(int n, u8 k, int v) { decl; for (int i = 0; i < n; i++) { body } return ret; }
FN(a0, , c[i] = (a[i] + b[i]) >> 1;, 0)
FN(a1, , c[i] = (a[i] + b[i] + 1) / 2;, 0)
FN(a2, , c[i] = (a[i] * k + b[i] * (255 - k)) >> 8;, 0)
FN(a3, , c[i] = (a[i] * 77 + b[i] * 150 + c[i] * 29) >> 8;, 0)
FN(a4, , c[i] = a[i] + b[i] > 255 ? 255 : a[i] + b[i];, 0)
FN(a5, , c[i] = a[i] - b[i] < 0 ? 0 : a[i] - b[i];, 0)
FN(a6, , c[i] ^= a[i]; b[i] >>= 3; a[i] += 7;, 0)
FN(a7, , s[i] = (s[i] * v) >> 15;, 0)
FN(a8, , s[i] = (s[i] + t[i]) >> 1; u[i] = u[i] << 3 | u[i] >> 13;, 0)
FN(w0, , x[i] = a[i];, 0)
FN(w1, , x[i] = p[i] * s[i];, 0)
FN(w2, , w[i] = (u8)(a[i] * 3 + b[i]);, 0)
FN(w3, , c[i] = x[i]; s[i] = x[i] >> 7;, 0)
FN(w4, , int d = p[i] - 3; x[i] = d * 1000 + d;, 0)       // 符号つきの途中の値を広げて使う
FN(w5, , s16 d = s[i] ^ t[i]; x[i] = d; w[i] = (unsigned)d >> 4;, 0)
FN(w6, , u8 d = a[i] + b[i]; s[i] = d; x[i] = d << 9;, 0)
FN(r0, unsigned q = 1, q += a[i];, q)
FN(r1, unsigned q = 1, q += p[i];, q)
FN(r2, unsigned q = 1, q -= (u8)(a[i] * 5);, q)          // 狭めてから広げる
FN(r3, unsigned q = 1, q -= (s8)(a[i] + b[i]);, q)
FN(r4, int q = 1, q += s[i] * t[i] >> 4;, q)
FN(r5, unsigned q = 1, q += a[i] * b[i]; q += u[i];, q)
FN(m0, int q = -1000, if (a[i] > q) q = a[i];, q)
FN(m1, int q = 1000, if (p[i] < q) q = p[i];, q)
FN(m2, unsigned q = 1000000; int r = -5, if (u[i] < q) q = u[i]; r = s[i] > r ? s[i] : r;, q * 31 + r)
FN(m3, unsigned q = 70000, if (a[i] > q) q = a[i];, q)
static unsigned hash(void) {
  unsigned h = 0;
  for (int i = 0; i < N; i += 1)
    h = h * 31 + (a[i] ^ b[i] * 3 ^ c[i] * 5) + (p[i] ^ s[i] * 7 ^ t[i]) + u[i] * 11 + (unsigned)x[i] * 13 + w[i];
  return h;
}
int main(void) {
  static unsigned (*const fn[])(int, u8, int) = {a0, a1, a2, a3, a4, a5, a6, a7, a8, w0, w1, w2, w3, w4, w5, w6,
                                                 r0, r1, r2, r3, r4, r5, m0, m1, m2, m3};
  static const int cnt[] = {0, 7, 16, 31, 33, 64, 99};
  for (int f = 0; f < 26; f += 1)
    for (int j = 0; j < 7; j += 1) {
      for (int i = 0; i < N; i += 1) {
        unsigned r = (i + j) * 2654435761u;
        a[i] = r >> 24, b[i] = r >> 9, c[i] = r >> 3, p[i] = r >> 17, s[i] = r >> 11, t[i] = r >> 5, u[i] = r >> 13;
        x[i] = r ^ 77, w[i] = r * 3;
      }
      unsigned r = fn[f](cnt[j], j * 40, 30000 - j * 9000);
      printf("%d %d %08x %08x\n", f, cnt[j], r, hash());
    }
}
