// 上から・下から続く 0 の数（2026-12-28 から組み込み。前はインラインアセンブリのマクロ）
#include <stdio.h>
#include <stdint.h>
#define NI __attribute__((noinline))
static NI int c4(unsigned x) { return __builtin_clz(x); }
static NI int c8(unsigned long x) { return __builtin_clzl(x); }
static NI int c9(unsigned long long x) { return __builtin_clzll(x); }
static NI int t4(unsigned x) { return __builtin_ctz(x); }
static NI int t8(unsigned long x) { return __builtin_ctzl(x); }
static NI int t9(unsigned long long x) { return __builtin_ctzll(x); }
static NI long neg(int x) { return __builtin_clz(x) * 100L + __builtin_ctz(x); }             // 負の int は 32 ビットで
static NI long wide(int x) { return __builtin_clzll(x) * 100L + __builtin_ctzll(x); }        // 64 ビットに符号拡張
static NI int narrow(unsigned long x) { return __builtin_clz(x) + 64 * __builtin_ctz(x); }   // 下の 32 ビットだけ
static NI int logs(unsigned x) { return 31 - __builtin_clz(x) + (31 ^ __builtin_clz(x)); }
static NI double fp(unsigned x) { return __builtin_ctz(x) * 0.5; }
static NI int bytes(uint64_t b, unsigned char *o) { int n = 0; while (b) { int s = __builtin_ctzll(b) & 56; o[n++] = s / 8; b &= ~((2ull << (s + 7)) - 1); } return n; }
static NI int loop(const unsigned *p, int n) { int s = 0; for (int i = 0; i < n; i++) s += p[i] ? __builtin_clz(p[i]) : 32; return s; }
static NI int set(uint64_t v) { int s = 0; for (; v; v &= v - 1) s = s * 7 + __builtin_ctzll(v); return s; }
static const int k[] = {__builtin_clz(1), __builtin_ctz(8), __builtin_clzll(1), __builtin_ctzll(1ull << 40), __builtin_clz(-1)};
int main(void) {
  switch (3) { case __builtin_ctz(8): printf("const\n"); }
  enum { LOG = 31 - __builtin_clz(4096) };
  printf("%d %d %d %d %d %d %d\n", k[0], k[1], k[2], k[3], k[4], LOG, (int)sizeof(__builtin_clz(1u)));
  uint64_t x = 88172645463325252ull;
  for (int i = 0; i < 70; i++) {
    x ^= x << 13, x ^= x >> 7, x ^= x << 17;
    uint64_t v = i < 64 ? x >> i : x << (i - 60);
    unsigned u = (unsigned)v | 1u << i % 32;
    unsigned char o[8]; int n = bytes(v & x << 3 & 0xff00ff0000ffff00, o), s = 0;
    for (int j = 0; j < n; j++) s = s * 9 + o[j];
    printf("%d %d %d %d %d %d %ld %ld %d %d %g %d %d\n", c4(u), c8(v | 1ul << i % 64), c9(v | 2), t4(u), t8(v | 1ul << i % 64), t9(v | 1ull << 63), neg(-(int)u | 4), wide(-(int)u | 4), narrow(v << 32 | u), logs(u), fp(u), s, set(v));
  }
  unsigned a[9] = {1, 0, 5, 77, 1u << 31, 0, 65536, 3, 9};
  printf("%d %d\n", loop(a, 9), loop(a + 4, 2));
}
