// ずらした入力・反転した入力にまとめた後の、値の幅の判定（ir_fits_r。2026-12-23）
#include <stdio.h>
#define N __attribute__((noinline))
N static int f1(unsigned p, unsigned q) { int x = (p & 1) | (q & 1) << 1; return !x; }
N static int f2(unsigned p, unsigned q) { int x = (p & 1) ^ (q & 1) << 1; return !x + 5; }
N static int f3(int a, int b, int c, int d) { int x = (a < b) | (c < d) << 1; int y = !x; return y * 3 + x; }
N static unsigned f4(unsigned p, unsigned q, unsigned n, int c) { unsigned x = (p & 1) | (q & 1) << 1; return c ? x : n + 1; }
N static int f5(unsigned p, unsigned q) { unsigned x = (p & 1) & ~(q & 1); return !x; }
N static unsigned long f6(unsigned p, unsigned long q) { return (p & 255) | ~q; }
N static unsigned long f7(unsigned p, unsigned q) { return p & ~q; }
N static unsigned long f8(unsigned p, unsigned q) { return (unsigned long)(p | ~q) + (p ^ ~q); }
N static unsigned long f9(unsigned long p, unsigned q) { return p & ~q; }
N static unsigned long f10(unsigned long p, unsigned long q, unsigned r) { return (p & ~q) ^ (p | ~(unsigned long)r); }
N static long f11(int p, int q) { return (p & ~q) + (long)(p | ~q) * 3 + (p ^ ~q); }
N static int f12(unsigned char p, unsigned char q) { return !(p & ~q) + ((unsigned char)~q ^ p); }
N static unsigned maj(unsigned a, unsigned b, unsigned c) { return (a & b) ^ (a & c) ^ (b & c); }
N static unsigned ch(unsigned e, unsigned f, unsigned g) { return (e & f) ^ (~e & g); }
N static unsigned long d1(unsigned long a, unsigned b, int c) { return (a & b) | (a & c); }
N static long d2(int a, long b, unsigned c) { return (b & a) ^ (c & b) ^ (a & 7); }
N static unsigned d3(unsigned a, unsigned b, unsigned c, unsigned *o) { unsigned x = a & b, y = a & c; *o = x; return x ^ y; }
N static int f13(unsigned p, unsigned q) { if (!((p & 1) | (q & 1) << 1)) return 7; return 9; }
int main(void) {
  static const unsigned long v[] = {0, 1, 2, 3, 0x80000000ul, 0xfffffffful, 0x123456789abcdefful, ~0ul, 0x7ffffffful};
  for (int i = 0; i < 9; i++)
    for (int j = 0; j < 9; j++) {
      unsigned long p = v[i], q = v[j], r = v[(i + j) % 9];
      unsigned o;
      printf("%d %d %d %u %d %lx %lx %lx %lx %lx %ld %d %x %x %lx %lx %x %d", f1(p, q), f2(p, q), f3(i, j, j, 4), f4(p, q, r, i & 1),
             f5(p, q), f6(p, q), f7(p, q), f8(p, q), f9(p, q), f10(p, q, r), f11(p & 0xffff, q & 0xffff), f12(p, q), maj(p, q, r),
             ch(p, q, r), d1(p, q, r), d2(p, q, r), d3(p, q, r, &o), f13(p, q));
      printf(" %x\n", o);
    }
  return 0;
}
