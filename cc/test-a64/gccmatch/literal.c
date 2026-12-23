// 構造体の複合リテラルの代入（*p = (T){...}）。スタックに組み立てずに写す先へ直接書く（ir_literal.c。2026-12-23）。
// 右辺が写す先を読む・途中で書き換わる・分岐・ループ・値を後で使う・ビットフィールド・入れ子・配列のメンバー
#include <stdio.h>
#include <string.h>
#define NI __attribute__((noinline))
typedef struct N { struct N *next; unsigned short k; unsigned a : 1, b : 3, c : 12; int len; const char *s; double d; float f; char t[6]; long pad[3]; } N;
typedef struct { int v[12]; struct { short x, y; } in; signed char e : 3, g : 5; long z; } M;
typedef union { long l[6]; int i[12]; char c[48]; } U;
static unsigned h = 1;
static void add(const void *p, int n) { for (int i = 0; i < n; i++) h = (h ^ ((const unsigned char *)p)[i]) * 16777619u; printf("%08x\n", h); }
static int calls;
static NI int side(N *t) { calls++; if (t) t->len = 77; return calls; }
static NI void swap(N *t) { *t = (N){.k = t->len, .len = t->k, .a = t->b, .b = t->a, .c = t->c + 1, .d = t->f, .f = t->d, .t = {t->t[1], t->t[0]}, .pad = {t->pad[2], 5, t->pad[0]}}; }
static NI void call(N *t) { *t = (N){.k = 3, .len = side(t), .c = t->len, .pad[1] = side(t) + t->len}; }
static NI void cond(N *t, int x) { *t = (N){.k = x, .len = x > 2 ? t->len : x, .b = x && t->k, .pad = {x || t->len}}; }
static NI void loop(N *t, int n) { for (int i = 0; i < n; i++) t[i] = (N){.k = i, .len = t[i ? i - 1 : 0].len + i, .c = i * 9, .a = i, .b = t[i].b + 1}; }
static NI int used(N *t, int x) { N u = *t; int r = (*t = (N){.len = x, .c = x}).len; return r + u.len + t->c; }
static NI int twice(N *p, N *q, int x) { *p = (N){.len = x, .k = q->len}; *q = (N){.len = p->k, .k = p->len, .pad[2] = p->pad[2]}; return p->len + q->len; }
static NI void addr(N *t, int x) { N *u = &(N){.len = x, .k = 9}; u->len++; *t = *u; u->len = 5; t->pad[0] = u->len; }
static NI void more(M *m, int x) { *m = (M){.v = {x, m->v[3], [7] = m->v[0]}, .in = {m->in.y, m->in.x}, .e = x, .g = m->e, .z = m->z + 1}; }
static NI void uni(U *u, int x) { *u = (U){.i = {u->i[5], x, u->i[0]}}; }
static NI void vol(volatile N *t, int x) { *t = (N){.len = x, .k = t->len}; }
static NI void part(char *b, int x) { *(M *)(b + 8) = (M){.v = {((M *)b)->v[1], ((M *)b)->v[2], x}, .z = ((M *)b)->z}; }   // 前の値とずれて重なる
static NI N ret(N *t, int x) { return (N){.len = t->len + x, .k = x, .a = 1, .s = 0}; }
// 写す前に、番地をほかの関数に渡す・読み直した値をほかの所に書く: 遅らせてはいけない
static int seen;
static NI void esc(N *t, int x) { N u = {0}; u.len = x; side(&u); u.c = u.len; *t = u; }
static NI void out(N *t, int x) { N u = {0}; u.b = x; seen = u.b; t->len = seen + 9; u.c = x * 3; t->k = u.c; *t = u; }
static NI int brn(N *t, int x) { N u = {0}; u.c = x; if (u.c > 5) seen += 100; *t = u; return seen; }
int main(void) {
  static N n[8]; static M m; static U u; static long buf[24];
  for (int i = 0; i < 8; i++) { n[i].k = i * 7; n[i].len = 40 + i; n[i].a = i; n[i].b = i; n[i].c = i * 99; n[i].d = i; n[i].f = i * 2; n[i].t[0] = i; n[i].t[1] = i + 9; n[i].pad[0] = i; n[i].pad[2] = -i; }
  swap(n + 3); add(n, sizeof n);
  call(n + 2); add(n, sizeof n);
  for (int i = 0; i < 6; i++) { cond(n + 1, i); add(n, sizeof n); }
  loop(n, 7); add(n, sizeof n);
  printf("%d\n", used(n + 4, 12)); add(n, sizeof n);
  printf("%d %d\n", twice(n, n + 1, 5), twice(n + 5, n + 5, 6)); add(n, sizeof n);
  addr(n + 6, 30); add(n, sizeof n);
  for (int i = 0; i < 4; i++) { m.v[3] += 3; m.in.x = i * 5; more(&m, i); add(&m, sizeof m); uni(&u, i + 1); add(&u, sizeof u); }
  esc(n + 1, 4); out(n + 2, 13); printf("%d ", seen); printf("%d ", brn(n + 3, 4)); printf("%d\n", brn(n + 4, 9)); add(n, sizeof n);
  vol(n + 7, 8); add(n, sizeof n);
  for (int i = 0; i < 24; i++) buf[i] = i * 0x100000003L;
  part((char *)buf, 6); add(buf, sizeof buf);
  n[2] = ret(n + 2, 4); n[3] = ret(n + 3, 5); add(n, sizeof n);
}
