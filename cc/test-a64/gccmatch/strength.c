// 誘導変数の強度の削減（ir_strength_reduce）: ループの変数の掛け算を足し算に置き換えても GCC と同じ結果
#include <stdio.h>
#include <stdint.h>

static double a[50][37], b[50][37];
static long big[200];

__attribute__((noinline)) static long f_int(int n, int k) {
  long s = 0;
  for (int i = 0; i < n; i++)
    s += (long)(i * 37) + (i + 3) * 37 + (i - 2) * k;
  return s;
}
__attribute__((noinline)) static long f_long(long lo, long hi, long k) {
  long s = 0;
  for (long i = lo; i < hi; i += 3)
    s ^= i * k + (i + 5) * 1000003L;
  return s;
}
__attribute__((noinline)) static long f_down(int n) {
  long s = 0;
  for (int i = n; i > -n; i -= 2)
    s += i * 123 + (i + 1) * 123;
  return s;
}
// 符号なしの 32 ビットは 2^32 で回る（強度の削減をしない）
__attribute__((noinline)) static unsigned f_uint(unsigned st, unsigned k) {
  unsigned s = 0;
  for (unsigned i = st; i != st + 40; i++)
    s += i * k + (i + 7) * 2654435761u;
  return s;
}
// ループの外でも掛け算の値を使う
__attribute__((noinline)) static long f_outside(int n) {
  long last = 0, s = 0;
  int i;
  for (i = 0; i < n; i++) {
    last = (long)i * 1000;
    s += last;
    if (s > 1000000)
      break;
  }
  return s + last + (long)i * 7;
}
__attribute__((noinline)) static double f_matrix(int rows, int cols) {
  double t = 0;
  for (int r = 0; r < 3; r++)
    for (int i = 0; i < rows; i++)
      for (int j = 0; j < cols; j++) {
        double s = 0;
        for (int k = 0; k < rows; k++)
          s += a[k][j] * b[i][k % cols];
        t += s;
      }
  return t;
}
__attribute__((noinline)) static long f_index(int n, int stride) {
  long s = 0;
  for (int i = 0; i < n; i++)
    s += big[(i * stride) % 200] + big[((i + 1) * stride) % 200];
  return s;
}
__attribute__((noinline)) static long f_char(void) {
  long s = 0;
  for (signed char c = -100; c < 100; c += 7)
    s += c * 300;
  for (unsigned short u = 65000; u != 100; u += 9)
    s += u * 3;
  return s;
}

// 番地を 1 回ごとに進めるポインタにする形（[B + T*K + c<<s]、[B + (T*K)<<s]）
typedef struct { double x, y, z; int id; } Pt;
static Pt pts[40];
static int grid[30][17];
__attribute__((noinline)) static double f_addr(int jj, long off) {
  double s = 0;
  for (int k = 0; k < 30; k++)                 // grid[k][jj]: B + k*68 + jj*4
    s += grid[k][jj] + grid[k][16 - jj];
  for (int k = 29; k >= 1; k -= 3)             // 負の歩幅、(k-1) の行
    s += grid[k - 1][jj] * 0.5;
  for (int i = 0; i < 39; i++) {               // 構造体の配列: B + i*32 + メンバー
    pts[i].y += pts[i + 1].x * 2;
    pts[i].id ^= i;
  }
  for (long i = off; i < off + 20; i++)        // 64 ビットの変数と、書き込み
    grid[i % 30][(i * 3) % 17] += (int)i;
  int *p = &grid[0][0];
  for (int k = 0; k < 30; k++)                 // ポインタ + k*17 + jj
    s += p[k * 17 + jj];
  return s + pts[7].y + pts[11].id;
}

int main(void) {
  for (int i = 0; i < 50; i++)
    for (int j = 0; j < 37; j++) {
      a[i][j] = i * 0.5 - j;
      b[i][j] = j * 0.25 + i;
    }
  for (int i = 0; i < 200; i++)
    big[i] = i * i - 77;
  printf("%ld %ld %ld\n", f_int(0, 5), f_int(100, -3), f_int(1000, 1 << 20));
  printf("%ld %ld\n", f_long(-50, 300, 77), f_long(1L << 40, (1L << 40) + 99, -5));
  printf("%ld %ld\n", f_down(10), f_down(1001));
  printf("%u %u\n", f_uint(0xffffffe0u, 13), f_uint(5, 0x80000001u));
  printf("%ld %ld\n", f_outside(10), f_outside(100000));
  printf("%.6f\n", f_matrix(50, 37));
  printf("%ld %ld\n", f_index(1000, 7), f_index(333, 13));
  printf("%ld\n", f_char());
  for (int i = 0; i < 30; i++)
    for (int j = 0; j < 17; j++)
      grid[i][j] = i * 31 - j * 7;
  for (int i = 0; i < 40; i++)
    pts[i] = (Pt){i, -i, i * 0.5, i * 3};
  printf("%.3f %.3f\n", f_addr(3, 0), f_addr(16, 1000));
  return 0;
}
