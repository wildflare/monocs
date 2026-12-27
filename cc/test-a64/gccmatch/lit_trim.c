// 構造体の代入 *p = (T){...} の 0 埋めを、後の書き込みが上書きする所だけ省く（ir_literal.c の lit_trim_zero）。
// 初めの中身を 0 以外で埋めておき、書かれなかった所が残らないことを見る（run.sh の 8c）
#include <stdio.h>
#include <string.h>
typedef struct { short x, bits, len; int next; } Dot;                 // 2 バイトの隙間（詰め物）がある
typedef struct { short a, b; int c, d; } Full12;
typedef struct { long a, b, c, d, e; } Full40;
typedef struct { int a[3]; char s[9]; float f; double g; long tail[4]; } Mix;
typedef struct { unsigned a : 3, b : 9; int c; long d[5]; } Bits;
typedef struct { char c[13]; } Odd;
#define N __attribute__((noinline))
N void dot(Dot *p, int x, int y) { *p = (Dot){.x = x, .bits = 1 << y, .len = 1, .next = -1}; }
N void full12(Full12 *p, int x) { *p = (Full12){x, x + 1, x + 2, p->c}; }
N void full12b(Full12 *p, int x) { *p = (Full12){.b = x, .d = p->a}; }
N void full40(Full40 *p, long x) { *p = (Full40){x, p->a, p->b, p->c, p->d}; }
N void full40b(Full40 *p, long x) { *p = (Full40){.b = x, .d = p->a}; }
N void full40c(Full40 *p, long x) { *p = (Full40){.a = x}; }
N void full40d(Full40 *p, long x) { *p = (Full40){.e = x}; }
N void mix(Mix *p, int x) { *p = (Mix){.a = {x, x, x}, .f = x, .tail = {1, 2, 3, x}}; }
N void mix2(Mix *p, int x) { *p = (Mix){.s = {x, 2, 3}, .g = x * 0.5, .tail = {[3] = x}}; }
N void bits(Bits *p, int x) { *p = (Bits){.a = x, .b = p->b + 1, .c = x, .d = {[4] = p->c}}; }
N void odd(Odd *p, int x) { *p = (Odd){.c = {1, 2, 3, 4, 5, 6, 7, 8, x, 10, 11, 12, 13}}; }
N void odd2(Odd *p, int x) { *p = (Odd){.c = {[12] = x}}; }
#define SHOW(T, call, ...) do { T v[3]; memset(v, 0x5a, sizeof v); T *p = &v[1]; call; const unsigned char *b = (void *)v; \
    printf("%d %d", b[sizeof(T) - 1], b[2 * sizeof(T)]); __VA_ARGS__; printf("\n"); } while (0)
#define P(e) printf(" %ld", (long)(e))
int main(void) {
  SHOW(Dot, dot(p, 7, 3), P(p->x), P(p->bits), P(p->len), P(p->next));
  SHOW(Full12, full12(p, 9), P(p->a), P(p->b), P(p->c), P(p->d));
  SHOW(Full12, full12b(p, 9), P(p->a), P(p->b), P(p->c), P(p->d));
  SHOW(Full40, full40(p, 9), P(p->a), P(p->b), P(p->c), P(p->d), P(p->e));
  SHOW(Full40, full40b(p, 9), P(p->a), P(p->b), P(p->c), P(p->d), P(p->e));
  SHOW(Full40, full40c(p, 9), P(p->a), P(p->b), P(p->c), P(p->d), P(p->e));
  SHOW(Full40, full40d(p, 9), P(p->a), P(p->b), P(p->c), P(p->d), P(p->e));
  for (int k = 0; k < 2; k++)
    SHOW(Mix, k ? mix2(p, 5) : mix(p, 5), for (int i = 0; i < 3; i++) P(p->a[i]); for (int i = 0; i < 9; i++) P(p->s[i]);
         P(p->f * 10), P(p->g * 10); for (int i = 0; i < 4; i++) P(p->tail[i]));
  SHOW(Bits, bits(p, 6), P(p->a), P(p->b), P(p->c); for (int i = 0; i < 5; i++) P(p->d[i]));
  for (int k = 0; k < 2; k++)
    SHOW(Odd, k ? odd2(p, 5) : odd(p, 5), for (int i = 0; i < 13; i++) P(p->c[i]));
  return 0;
}
