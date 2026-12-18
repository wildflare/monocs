// ビットフィールドの読み出し（ubfx・sbfx・tbz。ir_fold_bfx。2026-12-18）と、x の形のずらしの即値（32〜63）:
// 符号つき・なし、位置・幅、条件の中の 1 ビット、64 ビットの単位、ずらしの組み合わせ
#include <stdio.h>
#include <stdint.h>
struct B {
  unsigned a : 1, b : 1, c : 3, d : 7;
  int e : 5, f : 1;
  unsigned long long g : 33, h : 31;
  long long i : 40;
  signed char j : 3;
};
__attribute__((noinline)) static unsigned sum(struct B *p, int n) {
  unsigned s = 0;
  for (int k = 0; k < n; k++) {
    if (p[k].a) s += 1;
    if (p[k].b) s += 2;
    if (p[k].f) s += 4;
    if (!p[k].h) s += 8;
    s = s * 31 + p[k].c + p[k].d * 3 + (unsigned)p[k].e * 5 + (unsigned)(p[k].g >> 3) + (unsigned)p[k].i +
        (unsigned)p[k].j;
  }
  return s;
}
__attribute__((noinline)) static uint64_t shifts(uint64_t x, int64_t y) {
  uint64_t r = (x << 40) >> 50;
  r ^= (uint64_t)((int64_t)((uint64_t)y << 33) >> 60);
  r ^= (x << 7) >> 3;
  r ^= (uint64_t)((int64_t)((uint64_t)y << 12) >> 20);
  r ^= x >> 37;
  r ^= (uint64_t)(y >> 45);
  r ^= x << 48;
  r ^= (x << 63) >> 63;
  r ^= (uint64_t)((int64_t)((uint64_t)y << 63) >> 63);
  return r;
}
int main(void) {
  static struct B b[64];
  uint64_t seed = 88172645463325252ull;
  for (int k = 0; k < 64; k++) {
    unsigned char *p = (unsigned char *)&b[k];
    for (size_t q = 0; q < sizeof b[k]; q++) {
      seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
      p[q] = (unsigned char)seed;
    }
    printf("%d %u %u %u %u %d %d %llu %llu %lld %d\n", k, b[k].a, b[k].b, b[k].c, b[k].d, b[k].e, b[k].f,
           (unsigned long long)b[k].g, (unsigned long long)b[k].h, (long long)b[k].i, b[k].j);
  }
  printf("sum %u\n", sum(b, 64));
  for (int k = 0; k < 20; k++) {
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    printf("shifts %llx\n", (unsigned long long)shifts(seed, (int64_t)(seed * 0x9e3779b97f4a7c15ull)));
  }
  return 0;
}
