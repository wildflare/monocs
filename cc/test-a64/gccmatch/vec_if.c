// ループのベクトル化: 選ぶ形（if と ?:）・数える形・行列計算の内側・ループの中で変わらないメモリの値を、1 つずつ
#include <stdio.h>
#define N 100
typedef struct { float *d; int n; float k; unsigned char lim; } Mat;
static float A[16][N], B[16][N], C[16][N], f[N], g[N];
static int x[N], y[N];
static unsigned char b[N], c[N];
static char s[N], d[N];
static Mat M = {f, 0, 1.5f, 100};
static int Gt;
#define FN(name, decl, body, ret) __attribute__((noinline)) static unsigned name(int n, int t) { decl; for (int i = 0; i < n; i++) { body } return ret; }
__attribute__((noinline)) static unsigned mm(int n, int t) {
  for (int i = 0; i < 16; i++) for (int k = 0; k < 16; k++) for (int j = 0; j < n; j++) C[i][j] += A[i][k] * B[k][j];
  return t;
}
__attribute__((noinline)) static unsigned self(int n, int t) {    // 係数が書き込む範囲の中にある
  for (int i = 0; i < n; i++) f[i] = f[i] * f[t & 63];
  return 0;
}
__attribute__((noinline)) static unsigned scale(int n, int t) {
  Mat *m = &M;
  m->n = n;
  for (int i = 0; i < m->n; i++) m->d[i] *= m->k;
  return t;
}
FN(relu, , g[i] = f[i] < 0 ? 0 : f[i];, 0)
FN(clampf, , float v = f[i]; if (v < 0) v = 0; if (v > 1) v = 1; g[i] = v;, 0)
FN(fne, unsigned q = 0, if (f[i] != g[i]) q++;, q)          // NaN は != が成り立つ
FN(fnl, unsigned q = 0, if (!(f[i] < g[i])) q += 2;, q)
FN(cnt, unsigned q = 0, if (s[i] == (char)t) q++;, q)
FN(cnt2, unsigned q = 0, q += s[i] >= 'a' && s[i] <= 'z';, q)
FN(thr, , b[i] = c[i] > M.lim ? 255 : 0;, 0)
FN(upper, , d[i] = s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i];, 0)
FN(pos, int q = 0, if (x[i] > 0) q += x[i] >> 8; else q -= 3;, (unsigned)q)
FN(absd, , int e = (x[i] >> 1) - (y[i] >> 1); y[i] = e < 0 ? -e : e;, 0)
FN(ifel, , if (x[i] < y[i]) x[i] = t; else x[i] = y[i];, 0)
FN(nest, unsigned q = 0, q += c[i]; if (b[i] > 50) { if (c[i] > 50) q += b[i]; else q++; }, q)
FN(keep, unsigned q = 0, short v = b[i]; if (x[i] & 1) v = -300; y[i] = v; q += v;, q)      // 途中の値の幅が変わる
FN(keep2, unsigned q = 0, short v = x[i] >> 16; if (x[i] & 1) v = 3; y[i] = v * 2; q += v;, q)
FN(glob, , y[i] = x[i] > Gt ? x[i] : Gt - 1;, 0)
FN(orr, unsigned q = 0, q += x[i] ^ c[i]; if (b[i] < 9 || x[i] < 0 || !c[i]) q++;, q)
static unsigned hash(void) {
  unsigned h = 0;
  for (int i = 0; i < N; i += 1) {
    float v[3] = {f[i], g[i], C[3][i]};
    for (int k = 0; k < 3; k += 1) { union { float f; unsigned u; } z = {v[k]}; h = h * 31 + (v[k] != v[k] ? 1 : z.u); }
    h = h * 31 + (unsigned)x[i] + (unsigned)y[i] * 7 + b[i] * 3 + d[i];
  }
  return h;
}
int main(void) {
  static unsigned (*const fn[])(int, int) = {mm, self, scale, relu, clampf, fne, fnl, cnt, cnt2, thr, upper, pos, absd, ifel, nest, keep, keep2, glob, orr};
  static const int cnt[] = {0, 7, 16, 33, 64, 99};
  for (int k = 0; k < 19; k += 1)
    for (int j = 0; j < 6; j += 1) {
      for (int i = 0; i < N; i += 1) {
        unsigned r = (i * 7 + j) * 2654435761u;
        x[i] = r, y[i] = r * 5 ^ 99, b[i] = r >> 24, c[i] = i % 9 ? r >> 7 : 0, s[i] = r >> 25, d[i] = 0;
        f[i] = (int)(r >> 20) * 0.0009765625f - 2, g[i] = i % 3 ? f[i] : i % 5 - 1.5f;
        if (i % 11 == 5) f[i] = (union { unsigned u; float f; }){0x7fc00000}.f;
        if (i % 13 == 5) f[i] = -0.0f;
        for (int q = 0; q < 16; q += 1) A[q][i] = q - i * 0.5f, B[q][i] = q * i * 0.25f, C[q][i] = 0;
      }
      Gt = j * 1000 - 2000;
      unsigned r = fn[k](cnt[j], 97 + j * 3);
      printf("%d %d %08x %08x\n", k, cnt[j], r, hash());
    }
}
