// ポインタの差（割り切れる割り算を、ずらす・逆数の掛け算に。2026-12-28）
#include <stdio.h>
#define NI __attribute__((noinline))
#define T(n) typedef struct { char c[n]; } S##n; static NI long d##n(S##n *a, S##n *b) { return a - b; } \
  static NI int i##n(S##n *a, S##n *b) { return a - b; } static NI int l##n(S##n *a, S##n *b) { return a - b < 5; } \
  static NI void h##n(S##n *a, S##n *b, short *p, unsigned char *q, int *r) { *p = a - b; *q = b - a; *r = (int)(a - b) * 3; }
T(1) T(2) T(3) T(4) T(6) T(7) T(8) T(12) T(24) T(40) T(56) T(88) T(100) T(255) T(256) T(1000) T(4097)
static NI long hand(long *p, long *q) { return ((long)p - (long)q) / 8; }
static NI long hand2(char *p, char *q) { return (p - q) / 8; }
static NI unsigned mulw(unsigned long x) { return x * 0x123456789abcdefUL; }
static NI unsigned long mulx(unsigned long x, unsigned *p) { unsigned long y = x * 0xfedcba9876543211UL; *p = y; return y; }
static char buf[4097 * 300];
int main(void) {
  static const int k[] = {0, 1, 2, 5, 99, 127, 128, 299};
#define R(n) for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) { S##n *a = (S##n *)buf + k[x], *b = (S##n *)buf + k[y]; short p; unsigned char q; int r; h##n(a, b, &p, &q, &r); s = s * 31 + d##n(a, b) + i##n(a, b) * 7 + l##n(a, b) + p + q + r; } printf("%lx\n", s);
  unsigned long s = 0;
  R(1) R(2) R(3) R(4) R(6) R(7) R(8) R(12) R(24) R(40) R(56) R(88) R(100) R(255) R(256) R(1000) R(4097)
  unsigned u;
  printf("%ld %ld %ld %x %lx", hand((long *)0x1003, (long *)0x1010), hand2(buf, buf + 13), hand2(buf + 13, buf), mulw(0x123456789), mulx(0x987654321, &u)); printf(" %x\n", u);
}
