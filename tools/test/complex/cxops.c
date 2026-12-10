// 複素数の * / を乱数・特別な値でたくさん計算し、結果のビットの指紋を出す（NaN は 1 つにまとめる）。
// Linux（GCC + libgcc）と Monocs（slimcc + cc/rt/complex.c、GCC 版のカーネルは libgcc）で比べる
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t st = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd(void) { st ^= st << 13; st ^= st >> 7; st ^= st << 17; return st; }

static double pick(void) {
  static const uint64_t sp[] = {0, 1ULL << 63, 0x3ff0000000000000ULL, 0xbff0000000000000ULL,
                                0x7ff0000000000000ULL, 0xfff0000000000000ULL, 0x7ff8000000000000ULL,
                                0x0000000000000001ULL, 0x0010000000000000ULL, 0x7fefffffffffffffULL,
                                0x7fd0000000000000ULL, 0x3cb0000000000000ULL};
  uint64_t r = rnd(), b;
  if (r % 4 == 0)
    b = sp[(r >> 8) % (sizeof sp / sizeof sp[0])];
  else if (r % 4 == 1)
    b = rnd();
  else
    b = (0x3fe0000000000000ULL + ((rnd() % 64) << 52) - (32ULL << 52)) | (rnd() >> 12) | (r & 256 ? 1ULL << 63 : 0);
  double v;
  memcpy(&v, &b, 8);
  return v;
}

static uint64_t h[6];
static void mix(int k, const void *p, int n) {
  const unsigned char *c = p;
  for (int i = 0; i < n; i++)
    h[k] = (h[k] ^ c[i]) * 0x100000001b3ULL;
}
#define MIXV(k, T, v)                       \
  do {                                      \
    T v_ = (v);                             \
    if (v_ != v_) { mix(k, "N", 1); break; } \
    mix(k, &v_, sizeof v_);                 \
  } while (0)
#define MIXC(k, T, z) do { MIXV(k, T, __real__(z)); MIXV(k, T, __imag__(z)); } while (0)

int main(void) {
  for (int k = 0; k < 6; k++)
    h[k] = 0xcbf29ce484222325ULL;
  for (int i = 0; i < 200000; i++) {
    double a = pick(), b = pick(), c = pick(), d = pick();
    double _Complex x = __builtin_complex(a, b), y = __builtin_complex(c, d);
    MIXC(0, double, x * y);
    MIXC(1, double, x / y);
    float _Complex fx = __builtin_complex((float)a, (float)b), fy = __builtin_complex((float)c, (float)d);
    MIXC(2, float, fx * fy);
    MIXC(3, float, fx / fy);
    if (i % 20 == 0) {
      long double _Complex lx = __builtin_complex((long double)a, (long double)b * 0x1p-30L);
      long double _Complex ly = __builtin_complex((long double)c, (long double)d);
      MIXC(4, long double, lx * ly);
      MIXC(5, long double, lx / ly);
    }
  }
  const char *nm[] = {"muldc3", "divdc3", "mulsc3", "divsc3", "multc3", "divtc3"};
  for (int k = 0; k < 6; k++)
    printf("%s %016llx\n", nm[k], (unsigned long long)h[k]);
  return 0;
}
