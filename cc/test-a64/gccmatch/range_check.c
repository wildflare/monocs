// 範囲の確かめ（x >= A && x <= B を 1 回の比べに。ir_range_check。2026-12-18）: 型・端の値・順番・|| の形・値として使う形
#include <stdio.h>
#include <limits.h>
#include <stdint.h>
struct S { int m; unsigned char c; };
static int iv[] = {INT_MIN, INT_MIN + 1, -1000, -1, 0, 1, 9, 10, 47, 48, 57, 58, 96, 97, 122, 123, 255, 256,
                   INT_MAX - 1, INT_MAX};
static unsigned uv[] = {0, 1, 9, 10, 47, 48, 57, 58, 0x7fffffff, 0x80000000u, 0xfffffffeu, 0xffffffffu};
static long lv[] = {LONG_MIN, LONG_MIN + 1, -5000000000L, -1, 0, 1, 5000000000L, LONG_MAX - 1, LONG_MAX};
static unsigned long ulv[] = {0, 1, 99, 100, 0x8000000000000000ul, ULONG_MAX - 1, ULONG_MAX};
static signed char scv[] = {-128, -1, 0, 1, 65, 90, 91, 127};
__attribute__((noinline)) static int fi(int x) {
  int r = 0;
  if (x >= '0' && x <= '9') r |= 1;
  if (x <= 'z' && x >= 'a') r |= 2;          // 上が先
  if ('A' <= x && 'Z' >= x) r |= 4;          // 定数が左
  if (x > 47 && x < 58) r |= 8;              // < と >
  if (x < 0 || x > 255) r |= 16;             // 外
  if (x >= INT_MIN && x <= -1) r |= 32;      // 端
  if (x >= 0 && x <= INT_MAX) r |= 64;
  if (x >= 10 && x <= 9) r |= 128;           // 空
  if (x > INT_MAX - 1 || x < INT_MIN + 1) r |= 256;
  r += (x >= -5 && x <= 5) * 1000;           // 値として
  r += (x < -3 || x > 3) * 10000;
  return r;
}
__attribute__((noinline)) static int fu(unsigned x) {
  int r = 0;
  if (x >= 48 && x <= 57) r |= 1;
  if (x >= 0 && x <= 9) r |= 2;
  if (x >= 0x80000000u && x <= 0xffffffffu) r |= 4;
  if (x < 10 || x > 0xfffffffeu) r |= 8;
  if (x > 0 && x < 0x80000000u) r |= 16;
  return r;
}
__attribute__((noinline)) static int fl(long x) {
  int r = 0;
  if (x >= -5000000000L && x <= 5000000000L) r |= 1;
  if (x >= LONG_MIN && x <= 0) r |= 2;
  if (x < -1 || x > 1) r |= 4;
  if (x > LONG_MIN && x < LONG_MAX) r |= 8;
  return r;
}
__attribute__((noinline)) static int ful(unsigned long x) {
  int r = 0;
  if (x >= 99 && x <= 100) r |= 1;
  if (x >= 1 && x <= ULONG_MAX - 1) r |= 2;
  if (x < 100 || x > 0x8000000000000000ul) r |= 4;
  return r;
}
__attribute__((noinline)) static int fs(const struct S *s, const char *p, signed char c, volatile int *vp) {
  int r = 0;
  if (s->m >= 3 && s->m <= 7) r |= 1;        // メンバー
  if (s->c >= 'a' && s->c <= 'f') r |= 2;
  if (*p >= 'A' && *p <= 'Z') r |= 4;        // *p
  if (c >= -10 && c <= 10) r |= 8;           // signed char（int に広げてから）
  if (*vp >= 0 && *vp <= 5) r |= 16;         // volatile は 2 回読む（そのまま）
  int i = 0;
  if (iv[i++] >= -1 && iv[i++] <= 1) r |= 32;  // 副作用（そのまま）
  return r + i * 64;
}
int main(void) {
  unsigned long h = 0;
  for (unsigned i = 0; i < sizeof iv / sizeof *iv; i++) h = h * 31 + fi(iv[i]);
  for (unsigned i = 0; i < sizeof uv / sizeof *uv; i++) h = h * 31 + fu(uv[i]);
  for (unsigned i = 0; i < sizeof lv / sizeof *lv; i++) h = h * 31 + fl(lv[i]);
  for (unsigned i = 0; i < sizeof ulv / sizeof *ulv; i++) h = h * 31 + ful(ulv[i]);
  for (int m = 0; m < 10; m++)
    for (unsigned k = 0; k < sizeof scv / sizeof *scv; k++) {
      struct S s = {m, (unsigned char)(m + 'a' - 2)};
      char p = (char)scv[k];
      volatile int v = m - 2;
      h = h * 31 + fs(&s, &p, scv[k], &v);
    }
  printf("%lu\n", h);
  return 0;
}
