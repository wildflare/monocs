// slimcc の出すコードの速さを測るベンチマーク: 連立方程式（LU 分解、枢軸の選択つき）（tools/slimcc/appbench.sh）
#include <math.h>
#include <stdio.h>
#define N 100
static double a[N][N], b[N], x[N];
static void solve(void) {
  int p[N];
  for (int i = 0; i < N; i++) p[i] = i;
  for (int k = 0; k < N; k++) {
    int m = k;
    for (int i = k + 1; i < N; i++) if (fabs(a[p[i]][k]) > fabs(a[p[m]][k])) m = i;
    int t = p[k]; p[k] = p[m]; p[m] = t;
    for (int i = k + 1; i < N; i++) {
      double f = a[p[i]][k] /= a[p[k]][k];
      for (int j = k + 1; j < N; j++) a[p[i]][j] -= f * a[p[k]][j];
    }
  }
  for (int i = 0; i < N; i++) { double s = b[p[i]]; for (int j = 0; j < i; j++) s -= a[p[i]][j] * x[j]; x[i] = s; }
  for (int i = N - 1; i >= 0; i--) { double s = x[i]; for (int j = i + 1; j < N; j++) s -= a[p[i]][j] * x[j]; x[i] = s / a[p[i]][i]; }
}
int main(void) {
  double r = 0;
  for (int t = 0; t < 40; t++) {
    unsigned v = t + 1;
    for (int i = 0; i < N; i++) { for (int j = 0; j < N; j++) { v = v * 1103515245u + 12345; a[i][j] = (v >> 16) / 65536.0; } b[i] = i; }
    solve(); r += x[t];
  }
  printf("%.9f\n", r);
  return 0;
}
