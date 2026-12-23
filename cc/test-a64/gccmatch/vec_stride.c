// ループのベクトル化: 飛び飛びの並び（画素・座標）を 1 つずつ。配列のすぐ後ろは読めないページにして、外を読まないことも確かめる
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
typedef unsigned char u8;
typedef struct { u8 r, g, b; } RGB;
typedef struct { float x, y; } V2;
typedef struct { short v[4]; } Q;
#define NI __attribute__((noinline)) static
NI void gray(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i++) d[i] = (s[i * 3] * 77 + s[i * 3 + 1] * 150 + s[i * 3 + 2] * 29) >> 8; }
NI void red(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i++) d[i] = s[i * 3]; }            // 最後の画素の緑・青は読まない
NI void green(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i++) d[i] = s[i * 4 + 1] ^ 3; }
NI void inv(u8 *d, const u8 *s, int n) { RGB *p = (RGB *)d; memcpy(d, s, n * 3); for (int i = 0; i < n; i++) { p[i].r = 255 - p[i].r; p[i].g = ~p[i].g; p[i].b = p[i].b >> 1; } }
NI void bgr(u8 *d, const u8 *s, int n) { for (int i = 0; i < n * 3; i += 3) { d[i] = s[i + 2]; d[i + 1] = s[i + 1]; d[i + 2] = s[i]; } }
NI void rgba(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i++) { d[4 * i] = s[3 * i]; d[4 * i + 1] = s[3 * i + 1]; d[4 * i + 2] = s[3 * i + 2]; d[4 * i + 3] = 255; } }
NI void left(u8 *d, const u8 *s, int n) { short *o = (short *)d; const short *p = (const short *)s; for (int i = 0; i < n / 2; i++) o[i] = p[2 * i]; }
NI void cplx(u8 *d, const u8 *s, int n) { V2 *o = (V2 *)d; const V2 *p = (const V2 *)s; for (int i = 0; i < n / 4; i++) { o[i].x = p[i].x - p[i].y; o[i].y = p[i].x + p[i].y; } }
NI void quad(u8 *d, const u8 *s, int n) { Q *o = (Q *)d; const Q *p = (const Q *)s; for (int i = 0; i < n / 4; i++) { o[i].v[3] = p[i].v[0]; o[i].v[0] = p[i].v[1]; o[i].v[1] = p[i].v[2] * 3; o[i].v[2] = p[i].v[3]; } }
NI void even(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i += 2) d[i / 2] = s[i]; }         // i / 2 はしない
NI void step2(u8 *d, const u8 *s, int n) { for (int i = 0; i < n; i += 2) { d[i] = s[i] + i; d[i + 1] = s[i + 1]; } }
int main(void) {
  long pg = sysconf(_SC_PAGESIZE);
  u8 *a = mmap(NULL, pg * 4, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  mprotect(a + pg, pg, PROT_NONE);
  mprotect(a + 3 * pg, pg, PROT_NONE);
  static void (*const fn[])(u8 *, const u8 *, int) = {gray, red, green, inv, bgr, rgba, left, cplx, quad, even, step2};
  // 読む大きさ・書く大きさ（n の何倍か）。red は最後の画素の 1 バイト目まで、green は 2 バイト目まで
  static const int rd[] = {3, 3, 4, 3, 3, 3, 2, 2, 2, 1, 1}, less[] = {0, 2, 2, 0, 0, 0, 2, 0, 0, 1, 0}, wr[] = {1, 1, 1, 3, 3, 4, 1, 2, 2, 1, 1};
  static const int cnt[] = {4, 8, 16, 20, 32, 36, 64, 100, 128};
  for (int f = 0; f < 11; f += 1)
    for (int c = 0; c < 9; c += 1) {
      int n = cnt[c], len = n * rd[f] - less[f], wl = n * wr[f];
      u8 *s = a + pg - len, *d = a + 3 * pg - wl;
      for (int i = 0; i < len; i += 1) s[i] = i * 37 + (i >> 3);
      if (f == 7) for (int i = 0; i < len / 4; i += 1) ((float *)s)[i] = i * 0.5f - 7;
      memset(d, 0, wl);
      fn[f](d, s, n);
      unsigned h = 0;
      for (int i = 0; i < wl; i += 1) h = h * 31 + d[i];
      printf("%d %d %08x\n", f, n, h);
    }
}
