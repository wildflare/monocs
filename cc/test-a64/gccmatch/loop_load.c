// 別々の大域変数は重ならないとみなす・前に読んだ番地の読み出しをループの外に出す（2026-12-22）が、GCC と同じ結果か
#include <stdio.h>
static int n, h[64], g[64];
int e1[8], e2[8];
extern int alias_e1[8] __attribute__((alias("e1")));
typedef struct { int *p; int cap, n; } M;
static M gm;
__attribute__((noinline)) int f1(int k) { n = k; int s = 0; for (int i = 0; i < n; i++) { h[i] = i * 3; s += h[i] + n; g[i & 7] = s; if (i == 9) n = 12; } return s + n; }
__attribute__((noinline)) int find(M *m, int k) { int i = k & (m->cap - 1); while (m->p[i] && m->p[i] != k) i = (i + 1) & (m->cap - 1); return i; }
__attribute__((noinline)) int f2(int *q) { int s = 0; for (int i = 0; i < 8; i++) { s += n; *q += 1; h[i] = s; s += h[i]; } return s; }   // q は n を指しうる
__attribute__((noinline)) int f3(void) { int s = 0; for (int i = 0; i < 8; i++) { e1[i & 3] = i; s += e1[1]; alias_e1[1] += i; s = s * 5 + e1[1]; e2[1] = s; s += e2[1]; } return s; }
__attribute__((noinline)) int f4(int i) { extern int e1[8]; e1[2] = 5; { extern int e1[]; e1[i] = 7; } return e1[2]; }
__attribute__((noinline)) int f5(M *m, int k) { int s = 0; if (m->cap > 0) while (k-- > 0) { if (k & 1) s += m->cap; else m->cap += 2; } return s; }
__attribute__((noinline)) int f6(M *m, int k) { int c = k ? m->n : 0; while (k-- > 0) if (k == 3) c += m->n; return c; }   // m が NULL でも k が 0 なら読まない
__attribute__((noinline)) int f7(int i) { int a[4] = {1, 2, 3, 4}, b[4] = {5, 6, 7, 8}; int *p = i & 1 ? a : b; p[i & 3] = 9; h[i & 3] = 1; a[(i + 1) & 3] += h[i & 3]; return a[0] * 1000 + a[1] * 100 + a[2] * 10 + a[3] + b[0] + b[1] * 3 + b[2] * 5 + b[3] * 7; }
int main(void) {
  static int tab[16]; tab[3] = 5; tab[4] = 19; gm = (M){tab, 16, 3};
  printf("%d %d %d %d\n", f1(20), find(&gm, 35), find(&gm, 19), n);
  int r = f2(&n); printf("%d %d %d\n", r, f2(&g[3]), f2(&h[2]));
  r = f3(); printf("%d %d %d\n", r, f4(2), f4(3));
  printf("%d %d %d\n", f5(&gm, 9), f6(&gm, 6), f6(0, 0));
  for (int i = 0; i < 8; i++) printf("%d ", f7(i));
  printf("\n");
}
