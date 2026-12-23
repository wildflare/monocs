// 値で分岐するループの戻りの写しを分岐の前に寄せる（ir_hoist_edge_copies）と、定数の掛け算と足し算・引き算を madd・msub に
// （ir_mark_muladd）。2026-12-23
#include <stdio.h>

__attribute__((noinline)) static unsigned long digits(unsigned v) {
  unsigned long s = 0;
  while (v) { s = s * 3 + v % 10; v /= 10; }
  return s;
}
__attribute__((noinline)) static int gcd(int x, int y) {
  while (y) { int t = x % y; x = y; y = t; }
  return x;
}
// 分岐で調べる値（前の a）を、写しが書き換える
__attribute__((noinline)) static int rot(int a, int b, int c, int *n) {
  int t;
  do { t = a; a = b; b = c; c = t - 1; ++*n; } while (t);
  return a * 100 + b * 10 + c;
}
__attribute__((noinline)) static int rot2(int a, int b, int *n) {
  int t;
  do { t = a; a = b; b = t - 3; ++*n; } while (t & 4);
  return a * 1000 + b;
}
__attribute__((noinline)) static long rot3(long a, long b, long c) {
  long t, n = 0;
  do { t = a; a = b; b = c; c = t >> 1; n = n * 7 + a; } while (t);
  return n + a - b + c;
}
// 抜けた先で、写す前の値を使う
__attribute__((noinline)) static long old(unsigned v, unsigned *last) {
  unsigned p = 0, q;
  long n = 0;
  for (;;) { q = v / 7; n += v - q * 7; if (!q) break; p = v; v = q; }
  *last = v;
  return n * 100000 + p;
}
__attribute__((noinline)) static int bits(unsigned long v) {
  int n = 0;
  while (v) { v &= v - 1; n++; }
  return n;
}
#define MA(T, N, K) \
  __attribute__((noinline)) static T ma##N##K(T x, T y) { return x * K + y; } \
  __attribute__((noinline)) static T ms##N##K(T x, T y) { return y - x * K; } \
  __attribute__((noinline)) static T mr##N##K(T x, T y) { return x * K - y; } \
  __attribute__((noinline)) static long ml##N##K(T *p, int n) { T s = 1; long r = 0; \
    for (int i = 0; i < n; i++) { s = p[i] - s * K; r += s; s = (T)(s & 0x3fff) ; } return r; }
#define ALL(K) MA(int, i, K) MA(unsigned, u, K) MA(long, l, K) MA(short, s, K) MA(unsigned char, c, K)
ALL(10) ALL(12) ALL(6) ALL(100) ALL(60) ALL(65520) ALL(9) ALL(14)
#define P1(T, N, K) printf("%d %s: %ld %ld %ld %ld\n", K, #N, (long)ma##N##K((T)x, (T)y), (long)ms##N##K((T)x, (T)y), \
                           (long)mr##N##K((T)x, (T)y), ml##N##K((T[]){(T)x, (T)y, 5, 77, (T)-3}, 5));
#define PALL(K) P1(int, i, K) P1(unsigned, u, K) P1(long, l, K) P1(short, s, K) P1(unsigned char, c, K)

int main(void) {
  static const unsigned vs[] = {0, 1, 9, 10, 99, 100, 12345, 2147483647, 2147483648u, 4294967295u};
  for (int i = 0; i < 10; i++) {
    unsigned last;
    long o = old(vs[i], &last);
    printf("%u: %lu %ld %u %d\n", vs[i], digits(vs[i]), o, last, bits(vs[i] * 0x100000001ul));
  }
  for (int a = -30; a < 200; a += 17)
    for (int b = -7; b < 40; b += 9)
      printf("%d ", gcd(a, b));
  puts("");
  for (int a = 0; a < 6; a++)
    for (int b = 0; b < 5; b++) {
      int n = 0, m = 0;
      int r = rot(a, b, a ^ b, &n), q = rot2(a + 4, b + 3, &m);
      printf("%d/%d %d/%d %ld\n", r, n, q, m, rot3(a * 9, b * 5, a + b));
    }
  static const int xs[] = {0, 1, -1, 7, 1234, -4321, 32000};
  for (int i = 0; i < 7; i++)
    for (int j = 0; j < 7; j += 2) {
      int x = xs[i], y = xs[j];
      PALL(10) PALL(12) PALL(6) PALL(100) PALL(60) PALL(65520) PALL(9) PALL(14)
    }
  return 0;
}
