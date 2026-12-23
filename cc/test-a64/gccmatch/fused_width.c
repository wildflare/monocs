// まとめた後（積和・ずらした入力・ビットフィールドの取り出し）でも、32 ビットで計算・比較してよいかの判定が変わらないか
#include <stdio.h>
#define NI __attribute__((noinline)) static
typedef unsigned long ul;
NI int s1(int a, int b, int c) { return (a * b + c) >> 8; }
NI int s2(int a, int b, int c) { return (c - a * b) >> 3; }
NI void s3(int *q, const signed char *s, int n) { for (int i = 0; i < n; i++) q[i] = (s[i] * n + s[i + 1] * 3) >> 8; }
NI void s4(int *q, int a, int b, int c) { q[0] = (a * b + c) >> 8; q[1] = ((a * b + c) >> 31) ^ c; }
NI long s5(int a, int b, int c) { return ((a * b - c) >> 5) + 1L; }
NI unsigned s6(short *p, unsigned char b) { return (unsigned)((p[0] * b + p[1] * (255 - b)) >> 8) >> 15; }
NI int c1(unsigned a, unsigned b) { return ((ul)a | (ul)b << 32) != 0; }
NI int c2(unsigned a, unsigned b) { if ((ul)a | (ul)b << 32) return 3; return 4; }
NI int c3(unsigned a, unsigned b) { return ((ul)a | (ul)b << 32) == 5; }
NI int c4(unsigned a, unsigned b) { return ((ul)a ^ (ul)b << 40) < 100 ? a : b; }
NI int c5(int x) { return (long)((ul)(long)x << 40) >> 8 == 0; }
NI int c6(int x) { return (long)((ul)(long)x << 40) >> 8 > 7 ? 1 : 2; }
NI int c7(int x) { if ((long)((ul)(long)x << 40) >> 8) return 1; return 2; }
NI int c8(unsigned x) { return ((ul)x << 40) >> 8 < 1000; }
NI int c9(unsigned a, ul b) { return ((ul)a & b >> 32) == 1; }
NI int c10(unsigned a, unsigned b) { return !((ul)a | (ul)b << 32) ? 7 : 8; }
int main(void) {
  static const int v[] = {0, 1, 2, 5, -1, -3, 77, -128, 256, 255, -3000, 4096, 0x10000};
  static const signed char s[9] = {-100, -90, 50, -128, 127, -1, 3, -4, 9};
  int q[8] = {0};
  s3(q, s, 8);
  for (int i = 0; i < 8; i += 1) printf("%d ", q[i]);
  for (int i = 0; i < 13; i += 1)
    for (int j = 0; j < 13; j += 1) {
      int a = v[i], b = v[j];
      short p[2] = {(short)a, (short)b};
      s4(q, a >> 2, b, a);
      printf("\n%d %d: %d %d %d %d %ld %u |", a, b, s1(a >> 3, b, a), s2(a >> 3, b, b), q[0], q[1], s5(a >> 3, b, a), s6(p, b));
      printf(" %d %d %d %d %d %d %d %d %d %d", c1(a, b), c2(a, b), c3(a, b), c4(a, b), c5(a), c6(a), c7(a), c8(a), c9(a, (ul)b << 32),
             c10(a, b));
    }
  puts("");
}
