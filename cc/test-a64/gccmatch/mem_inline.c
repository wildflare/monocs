// 大きさが定数の memcpy・memmove・memset・memcmp と strlen を命令にする所（ir_libc.c）、読み替え（IR_F2B・IR_B2F）
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char a[256], b[256], c[256];
static unsigned h = 2166136261u;
static void mix(const void *p, int n) { for (int i = 0; i < n; i++) h = (h ^ ((const unsigned char *)p)[i]) * 16777619u; }
static void reset(void) { for (int i = 0; i < 256; i++) a[i] = i * 7 + 3, b[i] = i * 13 + (i >> 3), c[i] = b[i]; }

#define EACH(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18) X(19) \
  X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) X(32) X(33) X(34) X(36) X(39) X(40) X(47) X(48) X(55) \
  X(56) X(63) X(64) X(65) X(70)

#define COPY(n) \
  __attribute__((noinline)) static void copy##n(unsigned char *d, const unsigned char *s) { \
    unsigned char *r = memcpy(d + 1, s, n); mix(&(int){r - d}, 4); memset(d + 100, 0, n); memset(d + 180, 0x5a, n); } \
  __attribute__((noinline)) static void move##n(unsigned char *d, int k) { memmove(d + k, d + 5, n); } \
  __attribute__((noinline)) static int differs##n(const unsigned char *x, const unsigned char *y) { \
    int r = !memcmp(x, y, n) + 2 * (memcmp(x, y, n) == 0) + 4 * (memcmp(x, y, n) != 0) + 8 * (memcmp(x, y, n) > 0); \
    if (memcmp(x, y, n)) r += 16; \
    if (x[0] == y[0] && !memcmp(x, y, n)) r += 32; \
    return r + (memcmp(x, y, n) ? 64 : 128); }
EACH(COPY)

typedef struct { float x, y; } F2;
typedef struct { uint32_t a; uint16_t b; uint8_t c, d; } Mixed;
typedef union { float f; uint32_t u; } FU;
typedef union { double d; uint64_t u; struct { uint32_t lo, hi; } w; } DU;

__attribute__((noinline)) static float bits_to_f(uint32_t u) { float f; memcpy(&f, &u, sizeof f); return f; }
__attribute__((noinline)) static uint32_t f_to_bits(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }
__attribute__((noinline)) static int f_to_int(float f) { int u; memcpy(&u, &f, sizeof u); return u >> 3; }
__attribute__((noinline)) static uint64_t d_to_bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
__attribute__((noinline)) static double next_up(double d) { uint64_t u; memcpy(&u, &d, 8); u++; memcpy(&d, &u, 8); return d; }
__attribute__((noinline)) static float fast_inv(float x) {
  FU v = {.f = x}; v.u = 0x5f3759df - (v.u >> 1); return v.f * (1.5f - 0.5f * x * v.f * v.f); }
__attribute__((noinline)) static uint32_t high(double d) { DU v = {.d = d}; return v.w.hi ^ v.w.lo; }
__attribute__((noinline)) static double neg(double d) { DU v = {.d = d}; v.u ^= 1ULL << 63; return v.d; }
__attribute__((noinline)) static uint64_t two_floats(float x, float y) { F2 p = {x, y}; uint64_t u; memcpy(&u, &p, 8); return u; }
__attribute__((noinline)) static float loop_bits(const float *p, int n) {
  float s = 0; for (int i = 0; i < n; i++) { uint32_t u; memcpy(&u, &p[i], 4); u &= 0x7fffffff; float f; memcpy(&f, &u, 4); s += f; } return s; }
__attribute__((noinline)) static float maybe(int k, float x) { float f; uint32_t u = 0x40490fdb; if (k) memcpy(&f, &u, 4); else f = x; return f; }
__attribute__((noinline)) static uint64_t mixed(uint32_t x, unsigned y) { Mixed m = {x, y, y >> 3, y >> 5}; uint64_t u; memcpy(&u, &m, 8); m.b++; uint32_t t; memcpy(&t, (char *)&m + 4, 4); return u ^ t; }
__attribute__((noinline)) static uint32_t part(uint32_t x, uint8_t y) { uint32_t v = x; memcpy((char *)&v + 1, &y, 1); return v; }
__attribute__((noinline)) static uint16_t get16(const void *p) { uint16_t v; memcpy(&v, p, 2); return v; }
__attribute__((noinline)) static int get24(const void *p) { uint32_t v = 0; memcpy(&v, p, 3); return v; }
__attribute__((noinline)) static int64_t gets32(const void *p) { int32_t v; memcpy(&v, p, 4); return v; }
__attribute__((noinline)) static int kind(const char *s) {
  if (!memcmp(s, "\xff\xd8", 2)) return 1;
  if (!memcmp(s, "PNG", 3)) return 2;
  if (memcmp(s, "GIF8", 4) == 0) return 3;
  if (!memcmp(s, "a\0b", 4)) return 4;
  if (memcmp(s, "abcdefgh", 8) != 0 && memcmp("RIFFxx", s, 6) == 0) return 5;
  return memcmp(s, "abcdefgh12345678", 16) ? 0 : 6;
}

// そろっていない大きなオフセット
__attribute__((noinline)) static uint64_t far(const char *p, int i) {
  uint32_t a; uint64_t b; uint16_t c; memcpy(&a, p + 1001, 4); memcpy(&b, p + 4003, 8); memcpy(&c, p + i * 4 + 511, 2); return a + b * 3 + c; }
// 混ざる構造体・フレームを使わなくなる関数と使う関数（スタックを壊さないか）
typedef struct { float f; int i; } FI;
__attribute__((noinline)) static FI fi(FI a) { FI r = a; r.i += (int)r.f; r.f *= 2; return r; }
__attribute__((noinline)) static int via(int *p) { return *p + 1; }
__attribute__((noinline)) static int keep(int x) { int y; memcpy(&y, &x, 4); int z = via(&y); return z * y; }

int main(void) {
#define RUN(n) reset(); copy##n(a, b + 3); mix(a, 256); reset(); move##n(a, 3); move##n(a, 9); move##n(a, 5); mix(a, 256);
  EACH(RUN)
  printf("copies %08x\n", h);
  reset();
#define CMP(n) h ^= differs##n(b, c); for (int i = 0; i < (n) + 2; i++) { c[i] ^= 0x81; h = h * 31 + differs##n(b, c); c[i] ^= 0x81; }
  EACH(CMP)
  printf("compares %08x\n", h);
  float f[] = {1.5f, -2.25f, 1e-40f, -0.0f, 3e38f};
  for (int i = 0; i < 5; i++)
    printf("%08x %d %a %a %a\n", f_to_bits(f[i]), f_to_int(f[i]), bits_to_f(f_to_bits(f[i]) ^ 0x80400000), fast_inv(4 + i), maybe(i & 1, f[i]));
  double d[] = {1.0, -0.1, 5e-324, 1e300};
  for (int i = 0; i < 4; i++)
    printf("%016llx %a %08x %a\n", (unsigned long long)d_to_bits(d[i]), next_up(d[i]), high(d[i]), neg(d[i]));
  printf("%016llx %a\n", (unsigned long long)two_floats(1.5f, -3), loop_bits(f, 4));
  printf("%016llx %08x\n", (unsigned long long)mixed(0x12345678, 0xabcdef), part(0x11223344, 0xee));
  printf("%d %d %lld\n", get16(b + 3), get24(b + 5), (long long)gets32(b + 7));
  const char *s[] = {"\xff\xd8zzzzzzzzzzzzzzzz", "PNG             ", "GIF89a          ", "a\0b\0            ", "RIFFxx          ", "abcdefgh12345678", "abcdefgh1234567x"};
  for (int i = 0; i < 7; i++) printf("%d ", kind(s[i]));
  printf("%zu %zu %zu\n", strlen("hello"), strlen("ab\0cd"), strlen(""));
  static char big[5000];
  for (int i = 0; i < 5000; i++) big[i] = i * 11 + (i >> 5);
  int guard[4] = {1, 2, 3, 4};
  FI q = fi((FI){2.5f, 7});
  printf("%016llx %g %d %d %d\n", (unsigned long long)far(big, 3), q.f, q.i, keep(6), guard[0] + guard[1] * guard[2] - guard[3]);
  int n = 0;
  char buf[16] = {0};
  memcpy(buf + n++, "xy", 2); memcpy(buf + n++, "zw", 3);     // 副作用は 1 回
  printf("%d %s\n", n, buf);
}
