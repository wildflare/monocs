// int >> 定数を w レジスタの asr にする形（結果の下位 32 ビットだけを使うとき）と、使わない形
#include <stdio.h>
static int a[16] = {0, 1, -1, 7, -8, 2147483647, -2147483647 - 1, 12345, -12345, 255, -256, 65536, -65537, 3, -3, 1000000};
static signed char out8[16];
static short out16[16];
static int out32[16];
static long out64[16];
__attribute__((noinline)) static long f(int k, int c) {
  long s = 0;
  for (int i = 0; i < 16; i++) {
    int x = a[i] / 8 + c;                  // あふれない int の計算
    out8[i] = (x + a[(i + 1) % 16] / 4) >> 3;
    out16[i] = a[i] >> 15;                 // 4 バイトの読み出し
    out32[i] = (x * 3) >> 30;
    out64[i] = (long)(x - k) >> 2;          // 64 ビットに使う
    s += (x + k) >> 1;                      // long に足す（上位も要る）
    s += a[i] >> 0;
    s ^= (unsigned)((x - 5) >> 4);
  }
  return s;
}
int main(void) {
  long s = f(3, -7) + f(-100, 1000);
  for (int i = 0; i < 16; i++)
    s += out8[i] * 7 + out16[i] * 11 + out32[i] * 13 + out64[i];
  printf("%ld\n", s);
  return 0;
}
