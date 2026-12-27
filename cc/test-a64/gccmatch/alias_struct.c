// 構造体の型による「重ならない」の判定（2026-12-28）: 重なってよい形で、読み直しを省いたり順を入れ替えたりしないこと
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NI __attribute__((noinline))
// s->next の読み出しに、その先の配列のメンバー（位置 0）の目印が付いていた（前からの不具合）
typedef struct S { int arr[2]; struct S *next; } S;
static NI int chain(S *s, S *t, S *o) { int a = s->next->arr[1]; t->next = o; return a * 10 + s->next->arr[1]; }
typedef struct { S in; int k; } H;
static NI int chain2(H **s, H **t, H *o) { int a = (*s)->in.arr[1]; *t = o; return a * 10 + (*s)->in.arr[1]; }
// 入れ子の構造体は、中の型のポインタからも書ける
typedef struct { int a, b; } In;
typedef struct { long x; In in[3]; } Out;
static NI int nest(Out *o, In *i) { int r = o->in[1].b; i->b = 7; return r * 10 + o->in[1].b; }
static NI int nest2(In *i, Out *o, int k) { int r = i->b; o->in[k].b = 9; return r * 10 + i->b; }
static NI int whole(Out *o, Out *p, int k) { int r = o->in[k].a; p->in[1] = (In){4, 5}; p->in[2].a = 6; return r * 100 + o->in[1].a * 10 + o->in[k].a; }
// 共用体の中
typedef union { In i; struct { short s[4]; } h; double d; } Un;
static NI int uni(Un *u, Un *v) { u->i.a = 0x10002; v->h.s[0] = 5; return u->i.a; }
static NI int uni2(Un *u, In *i) { u->i.a = 3; i->a = 4; return u->i.a; }
// 文字の配列の中に作った構造体
typedef struct { int n; _Alignas(8) unsigned char buf[64]; } Box;
static NI int inbox(Box *b, In *i) { int r = b->buf[0]; i->a = 0x41; return r * 1000 + b->buf[0]; }
static NI int inbox2(Box *b, In *i) { int r = i->a; b->buf[0] = 1; return r * 1000 + i->a; }
// 変数の一部・変数より大きい構造体
int g1; In g2; Out g3; int g4[4];
static NI int vars(In *i, Out *o, int *p) { int r = g1 + g2.a + g3.in[0].a + g4[1]; i->a = 5; o->in[0].a = 6; *p = 7; return r * 1000 + g1 * 100 + g2.a * 10 + g3.in[0].a + g4[1]; }
// 同じ場所を別の型で使い回す（読む → 書く の順を入れ替えない）
typedef struct F { struct F *link; float f[6]; } F;
typedef struct { double v[2]; int w[4]; } G;
static NI double reuse(void *m, int n) { F *f = m; double s = 0; for (int i = 0; i < n; i++) { f->f[0] = i; f->f[1] = 2; f->f[2] = i * 3; s += f->f[0] * f->f[1] + f->f[2] * 0.5f; G *g = m; g->v[0] = s * 2; g->v[1] = 1; g->w[0] = 3; s = g->v[0] * 0.25 + g->v[1] + g->w[0]; f = m; } return s; }
static NI int reuse2(void *m) { In *a = m; a->a = 1; a->b = 2; int r = a->a + a->b * 2; S *s = m; s->next = NULL; s->arr[0] = 30; s->arr[1] = 40; return r + s->arr[0] + s->arr[1]; }
// 互いに関係のない構造体（省いてよい）
typedef struct { int v[6]; int fl; } FV; typedef struct { unsigned char v[3], n; } TV;
int cnt;
static NI int xf(FV *f, const TV *t) { int s = 0; for (int i = 0; i < cnt; i++, f++, t++) { f->v[0] = t->v[0] + t->v[1]; f->v[1] = t->v[0] * 2 + t->v[2]; f->v[5] = t->n; f->fl = i; s += f->v[1]; } return s; }
int main(void) {
  S a = {{1, 2}}, b = {{3, 4}}, c = {{5, 6}}; a.next = &b;
  printf("%d ", chain(&a, &a, &c));
  H h1 = {{{1, 2}}}, h2 = {{{3, 4}}}, *hp = &h1; printf("%d ", chain2(&hp, &hp, &h2));
  Out o = {1, {{1, 2}, {3, 4}, {5, 6}}}; printf("%d %d ", nest(&o, &o.in[1]), nest2(&o.in[2], &o, 2)); printf("%d ", whole(&o, &o, 2));
  Un u; printf("%x %d ", uni(&u, &u), uni2(&u, &u.i));
  Box x = {0}; In *i = (In *)x.buf; i->a = 9; printf("%d ", inbox(&x, i)); i->a = 0x1234; printf("%d ", inbox2(&x, i));
  g1 = 1; g2.a = 2; g3.in[0].a = 3; g4[1] = 4; printf("%d ", vars(&g2, &g3, &g4[1])); printf("%d ", vars(&g3.in[0], &g3, &g1));
  void *m = malloc(64); printf("%g %d ", reuse(m, 5), reuse2(m));
  FV fv[4]; TV tv[4] = {{{1, 2, 3}, 4}, {{5, 6, 7}, 8}, {{9, 10, 11}, 12}}; cnt = 4; printf("%d %d\n", xf(fv, tv), fv[1].v[1]);
}
