// 埋めるループ・写すループを memset・memcpy に（ir_loop_idiom。2026-12-18）: 型・<= と <・向き・回らないとき・
// 終わった後の変数の値・2 次元配列の行・ポインタ・重なりうる形（置き換えない）・埋める値のバイトがそろわない形
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#define W 37
static uint8_t a8[8][W], b8[8][W];
static int16_t a16[100], b16[100];
static int32_t a32[100], b32[100];
static int64_t a64[100], b64[100];
static char *ptrs[50];
static unsigned sum(const void *p, size_t n) {
  const unsigned char *c = p;
  unsigned s = 0;
  for (size_t i = 0; i < n; i++)
    s = s * 131 + c[i];
  return s;
}
__attribute__((noinline)) static int fill8(int lo, int hi, int row) {
  int i;
  for (i = lo; i < hi; i++)
    a8[row][i] = 0x5a;
  return i;
}
__attribute__((noinline)) static int fill8le(int lo, int hi) {
  int i;
  for (i = lo; i <= hi; i++)
    a8[3][i] = (uint8_t)-1;
  return i;
}
__attribute__((noinline)) static int fill32(int lo, int hi) {
  int i;
  for (i = lo; hi > i; i++)     // 向きが逆
    a32[i] = -1;
  return i;
}
__attribute__((noinline)) static int fill32odd(int lo, int hi) {
  int i;
  for (i = lo; i < hi; i++)
    a32[i] = 0x01010102;        // バイトがそろわない（memset にしない）
  return i;
}
__attribute__((noinline)) static long fill64(long lo, long hi) {
  long i;
  for (i = lo; i < hi; i++)
    a64[i + 3] = 0;
  return i;
}
__attribute__((noinline)) static int fill16p(int16_t *p, int n) {
  int i;
  for (i = 0; i < n; i++)
    p[i] = 0x2323;
  return i;
}
__attribute__((noinline)) static int fillptr(int n) {
  int i;
  for (i = 0; i < n; i++)
    ptrs[i] = 0;
  return i;
}
__attribute__((noinline)) static int copy8(int lo, int hi, int y) {
  int x;
  for (x = lo; x < hi; x++)
    a8[y][x] = b8[y][x];
  return x;
}
__attribute__((noinline)) static int copy16(int lo, int hi) {
  int i;
  for (i = lo; i <= hi; i++)
    a16[i] = b16[i + 2];
  return i;
}
__attribute__((noinline)) static int copy32ov(int lo, int hi) {
  int i;
  for (i = lo; i < hi; i++)
    a32[i + 1] = a32[i];        // 同じ配列（前へずらして写す。memcpy・memmove とは結果が違う）
  return i;
}
__attribute__((noinline)) static int copyp(int32_t *d, const int32_t *s, int n) {
  int i;
  for (i = 0; i < n; i++)
    d[i] = s[i];                // 重なりうるポインタ（置き換えない）
  return i;
}
__attribute__((noinline)) static int copy64(int n) {
  int i;
  for (i = 0; i < n; i++)
    b64[i] = a64[i];
  return i;
}
static void init(void) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < W; x++) {
      a8[y][x] = (uint8_t)(x * 7 + y);
      b8[y][x] = (uint8_t)(x * 3 + y * 11);
    }
  for (int i = 0; i < 100; i++) {
    a16[i] = (int16_t)(i * 1000);
    b16[i] = (int16_t)(i * 77 - 3000);
    a32[i] = i * 100003;
    b32[i] = -i;
    a64[i] = (int64_t)i << 40;
    b64[i] = i;
  }
}
static void dump(const char *name, int r) {
  printf("%-10s %4d %08x %08x %08x %08x\n", name, r, sum(a8, sizeof a8), sum(a16, sizeof a16),
         sum(a32, sizeof a32), sum(a64, sizeof a64) ^ sum(b64, sizeof b64) ^ sum(ptrs, sizeof ptrs));
}
int main(void) {
  int ranges[][2] = {{0, 0}, {0, 1}, {3, 10}, {5, 4}, {0, W}, {10, 10}, {1, W - 1}, {-3, -5}};
  for (size_t k = 0; k < sizeof ranges / sizeof *ranges; k++) {
    int lo = ranges[k][0], hi = ranges[k][1];
    int clo = lo < 0 ? 0 : lo, chi = hi > W ? W : hi;
    init();
    dump("fill8", fill8(clo, chi, k & 7));
    init();
    dump("fill8le", fill8le(clo, chi - 1));
    init();
    dump("fill32", fill32(clo, chi));
    init();
    dump("fill32odd", fill32odd(clo, chi));
    init();
    dump("fill64", (int)fill64(clo, chi));
    init();
    dump("fill16p", fill16p(a16 + clo, chi - clo));
    init();
    dump("fillptr", fillptr(chi));
    init();
    dump("copy8", copy8(clo, chi, (int)(k & 7)));
    init();
    dump("copy16", copy16(clo, chi - 1));
    init();
    dump("copy32ov", copy32ov(clo, chi));
    init();
    dump("copyp", copyp(a32 + 1, a32, chi));
    init();
    dump("copy64", copy64(chi));
  }
  return 0;
}
