// -fopt-info の試験（make cc-test の 15）: 速くした所と、できなかった理由
#include <stdio.h>
#include <string.h>
static int sq(int x) { return x * x; }
static int later(int x);
static int fact(int n) { return n < 2 ? 1 : n * fact(n - 1); }
__attribute__((noinline)) static int ni(int x) { return x + 1; }
float sumf(float *a, int n) { float s = 0; for (int i = 0; i < n; i++) s += a[i]; return s; }
int sumi(int *a, int n) { int s = 0; for (int i = 0; i < n; i++) s += a[i]; return s; }
long suml(int *a, int n) { long s = 0; for (int i = 0; i < n; i++) s += a[i]; return s; }
void idx(int *a, int *b, int n) { for (int i = 0; i < n; i++) a[i] = b[a[i]]; }
void rd(int *a, int n) { for (int i = 0; i < n; i++) a[i] = ni(a[i]); }
void dv(int *a, int n) { for (int i = 0; i < n; i++) a[i] = a[i] / 3; }
void rev(int *a, int n) { for (int i = n - 1; i >= 0; i--) a[i] += 1; }
int find(int *a, int n) { for (int i = 0; i < n; i++) if (a[i] == 3) return i; return -1; }
void cw(int *a, int n) { for (int i = 0; i < n; i++) if (a[i] > 9)
   a[i] = 9; }
void z(int *a, int n) { for (int i = 0; i < n; i++) a[i] = 0; }
void fib(int *a, int n) { for (int i = 2; i < n; i++) a[i] = a[i-1] + a[i-2]; }
void col(int *a, int n) { for (int i = 0; i < n; i++) a[i * 100] += 1; }
void l8(long *a, int n) { for (int i = 0; i < n; i++) a[i] += 1; }
int len(const char *s) { int n = 0; while (s[n]) n++; return n; }
void four(int *a) { for (int i = 0; i < 4; i++) a[i] += i; }
void mm(float *a, float *b, float *c, int n) {
  for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) { float s = 0; for (int k = 0; k < n; k++) s += a[i*n+k] * b[k*n+j]; c[i*n+j] = s; } }
long double ld(long double x) { return x * 2; }
int g; void gl(int *a, int n) { for (int i = 0; i < n; i++) g += a[i]; }
void fsq(float *a, int n) { for (int i = 0; i < n; i++) a[i] = a[i] / (a[i] + 1); }
int main(void) { int a[8] = {1}; for (int k = 0; k < 8; k++) a[k] = sq(a[k]); printf("%d %d %d\n", a[0], later(2), fact(5)); return 0; }
static int later(int x) { return x + 2; }
