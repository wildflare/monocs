// ずらした入力（add x, a, b, lsl #k など。ir_fold_shifted）と論理即値（and x, a, #mask。2026-12-18）
#include <stdio.h>
#include <stdint.h>
static uint64_t u[12] = {0, 1, 0x8000000000000000u, 0xffffffffffffffffu, 0x123456789abcdef0u, 255, 256,
                         0xffffffff, 0x100000000u, 0xdeadbeefcafebabeu, 7, 0x5555555555555555u};
static int64_t s[12] = {0, 1, -1, INT64_MIN, INT64_MAX, -256, 255, 0x7fffffff, -0x80000000LL, 12345678901234LL,
                        -987654321, 42};
static uint32_t w[12] = {0, 1, 0xffffffff, 0x80000000, 0x12345678, 255, 0xdeadbeef, 7, 0x10000, 0xfffe, 3, 0x55555555};
static int iv[12] = {0, 1, -1, 2147483647, -2147483647 - 1, 255, -256, 12345, -12345, 65536, -65537, 3};
__attribute__((noinline)) static uint64_t f64(int n) {
  uint64_t h = 0;
  for (int i = 0; i < n; i++) {
    uint64_t a = u[i], b = u[(i + 5) % 12];
    int64_t x = s[i], y = s[(i + 7) % 12];
    h += a + (b << 3);
    h ^= a - (b >> 7);
    h += (a & (b >> 63)) | (b << 0);
    h ^= (a | (b << 63)) + ((uint64_t)x + (uint64_t)(y >> 5));
    h += ((uint64_t)x - (uint64_t)(y >> 63)) ^ (((uint64_t)x << 1) & (uint64_t)y);
    h ^= (a >> 13) + b;                    // a 側がずらしたもの（入れ替える）
    h += a & 0xff;                          // 論理即値
    h ^= a | 0xff00ff00ff00ff00u;
    h += a ^ 0x5555555555555555u;
    h ^= (uint64_t)(x & -256);
    h += a & 0xffffffff;                    // w では書けない形（レジスタのまま）
    h ^= a & 0x7ffffffffffffffeu;
    h = (h << 7) ^ (h >> 57);
  }
  return h;
}
__attribute__((noinline)) static uint64_t f32(int n) {
  uint32_t h = 0;
  int t = 0;
  for (int i = 0; i < n; i++) {
    uint32_t a = w[i], b = w[(i + 3) % 12];
    int x = iv[i] / 4, y = iv[(i + 5) % 12] / 4;
    h += a + (b << 5);
    h ^= a - (b >> 9);
    h ^= (a & 0xff) | (b & 0xf0f0f0f0) | 0x80;
    h += (a ^ (b >> 24)) & 0x3f;
    t += x + (y >> 3);
    t ^= x & (int)((unsigned)y << 2);
    t += (x >> 31) ^ 0x55;
    h = (h << 3) | (h >> 29);
    long wide = x + y * 4;                 // int の計算（w）の結果を long に（sxtw）
    h ^= (uint32_t)wide + (uint32_t)(wide >> 40);
    t -= (x >> 3) - (y >> 30);             // asr の w の形
    h += (a >> 31) + (b >> 1) * 3 + (uint32_t)(x >> 31);
    h ^= (uint32_t)(4 * x + (y >> 2));
  }
  return h ^ (uint64_t)(uint32_t)t << 32;
}
int main(void) {
  uint64_t r = 0;
  for (int n = 0; n <= 12; n++)
    r = r * 31 + f64(n) + f32(n);
  printf("%llx\n", (unsigned long long)r);
  return 0;
}
