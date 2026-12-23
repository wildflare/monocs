// slimcc の出すコードの速さを測るベンチマーク: FFT（複素数、1024 点）（tools/slimcc/appbench.sh）
#include <math.h>
#include <stdio.h>
#define N 1024
static double re[N], im[N], wr[N / 2], wi[N / 2];
static void fft(void) {
  for (int i = 1, j = 0; i < N; i++) {
    int bit = N >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { double t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (int len = 2; len <= N; len <<= 1) {
    int half = len / 2, st = N / len;
    for (int i = 0; i < N; i += len)
      for (int k = 0; k < half; k++) {
        double c = wr[k * st], s = wi[k * st];
        double xr = re[i + k + half] * c - im[i + k + half] * s, xi = re[i + k + half] * s + im[i + k + half] * c;
        re[i + k + half] = re[i + k] - xr; im[i + k + half] = im[i + k] - xi;
        re[i + k] += xr; im[i + k] += xi;
      }
  }
}
int main(void) {
  for (int i = 0; i < N / 2; i++) { wr[i] = cos(2 * M_PI * i / N); wi[i] = -sin(2 * M_PI * i / N); }
  for (int i = 0; i < N; i++) re[i] = (i * 37 % 101) / 101.0;
  for (int t = 0; t < 400; t++) { fft(); for (int i = 0; i < N; i++) { re[i] /= 32; im[i] /= 32; } }
  printf("%.9f %.9f\n", re[3], im[5]);
  return 0;
}
