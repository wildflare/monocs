// __builtin_bswap16・32・64（定数は畳む、ほかは rev・rev16。2026-12-11）
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static const uint32_t K32 = __builtin_bswap32(0x01020304);           // 定数の式（static の初期化子）
static const uint64_t K64 = __builtin_bswap64(0x0102030405060708ULL);
static const uint16_t K16 = __builtin_bswap16(0xabcd);
static uint8_t buf[64];
static int calls;
static uint32_t next(void) { return 0x80000000u + (uint32_t)calls++ * 0x01010101u; }
__attribute__((noinline)) static int kind(uint32_t v) {
  switch (v) {
  case __builtin_bswap32(1): return 1;   // case にも書ける
  case __builtin_bswap32(0xff): return 2;
  default: return 0;
  }
}
__attribute__((noinline)) static uint64_t f(const uint8_t *p, int n, int16_t s, int32_t i, int64_t l, signed char c) {
  uint64_t h = 0;
  for (int k = 0; k + 8 <= n; k += 8) {      // ループの中（読み出しのバイトの並びを入れ替える）
    uint64_t v;
    uint32_t w;
    uint16_t x;
    memcpy(&v, p + k, 8);
    memcpy(&w, p + k + 1, 4);
    memcpy(&x, p + k + 3, 2);
    h = h * 31 + __builtin_bswap64(v) + __builtin_bswap32(w) + __builtin_bswap16(x);
  }
  h ^= __builtin_bswap16(s) + __builtin_bswap32(i) + __builtin_bswap64(l);   // 符号つきの入力（負の数も）
  h += __builtin_bswap16(c) * 3u + __builtin_bswap32(c) + __builtin_bswap16((uint16_t)(i >> 3));
  h += __builtin_bswap32(next());            // 引数の副作用は 1 回
  h += __builtin_bswap16(__builtin_bswap16(s)) == (uint16_t)s;
  h += sizeof(__builtin_bswap16(s)) * 100 + sizeof(__builtin_bswap32(s)) * 10 + sizeof(__builtin_bswap64(s));
  return h;
}
int main(void) {
  for (int i = 0; i < 64; i++)
    buf[i] = (uint8_t)(i * 37 + 11);
  printf("%08x %016llx %04x\n", K32, (unsigned long long)K64, K16);
  printf("%d %d %d\n", kind(0x01000000), kind(0xff000000), kind(7));
  printf("%llx %d\n", (unsigned long long)f(buf, 64, -2, -123456789, -9876543210LL, -5), calls);
  printf("%llx %d\n", (unsigned long long)f(buf + 3, 50, 0x7fff, 0x12345678, 0x123456789abcdefLL, 100), calls);
#if __has_builtin(__builtin_bswap32)
  puts("has_builtin");
#endif
  return 0;
}
