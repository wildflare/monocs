// 分岐で負でないとわかる平方根は、errno の確かめを省く（2026-12-22）。負・NaN で errno が GCC と同じか
#include <errno.h>
#include <math.h>
#include <stdio.h>
#define F __attribute__((noinline)) static
F double a1(double q) { return q > 0 ? sqrt(q) : -1; }
F double a2(double q) { if (q < 0) return -2; return sqrt(q); }
F double a3(double q) { return q < 0 ? sqrt(q) : 3; }          // 省いてはいけない
F double a4(double q) { return q > -1 ? sqrt(q) : 4; }         // 同じ
F double a5(double q, double r) { return q > 0 ? sqrt(r) : 5; } // 同じ
F double a6(double q) { if (!(q >= 1)) return sqrt(q); return 6; }  // 同じ
F double a7(double q) { double s = 0; for (int i = 0; i < 3; i++) { if (0 < q) s += sqrt(q); q -= 2; } return s; }
F float b1(float q) { return q >= 0.5f ? sqrtf(q) : -1; }
F float b2(float q) { if (0 > q) return -2; return sqrtf(q); }
F double c1(double q) { if (q > 0) q = q - 5; return sqrt(q); }  // 書き換えた後（省いてはいけない）
F double c2(double q) { double r = 0; if (q <= 0) goto out; r = sqrt(q); out: return r + sqrt(q); }  // 2 つ目は省けない
#define T(e) do { errno = 0; double v = e; int k = errno; if (v != v) printf(#e " nan %d\n", k); else printf(#e " %.6g %d\n", v, k); } while (0)
int main(void) {
  static const double x[] = {4, 0, -0.0, -3, 2.25, INFINITY, -INFINITY, NAN, 1e-310, -1e-310, -0.5};
  for (int i = 0; i < 11; i++) {
    double q = x[i];
    T(a1(q)); T(a2(q)); T(a3(q)); T(a4(q)); T(a5(q, -q)); T(a6(q)); T(a7(q)); T(b1(q)); T(b2(q)); T(c1(q)); T(c2(q));
  }
}
