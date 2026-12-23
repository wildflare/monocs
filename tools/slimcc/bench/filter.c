// slimcc の出すコードの速さを測るベンチマーク: 双二次フィルターと PID（float、前の値を使うので並べられない）（tools/slimcc/appbench.sh）
#include <stdio.h>
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } Biquad;
static float biquad(Biquad *f, float x) { float y = f->b0 * x + f->z1; f->z1 = f->b1 * x - f->a1 * y + f->z2; f->z2 = f->b2 * x - f->a2 * y; return y; }
typedef struct { float kp, ki, kd, i, prev, lo, hi; } Pid;
static float pid(Pid *p, float e) { p->i += e * 0.001f; float d = (e - p->prev) * 1000; p->prev = e; float u = p->kp * e + p->ki * p->i + p->kd * d; return u < p->lo ? p->lo : u > p->hi ? p->hi : u; }
int main(void) {
  Biquad f[4] = {{0.2f, 0.4f, 0.2f, -0.5f, 0.3f}, {0.3f, 0.1f, 0.3f, -0.4f, 0.1f}, {0.1f, 0.2f, 0.1f, -0.9f, 0.3f}, {0.5f, 0, -0.5f, -0.2f, 0.2f}};
  Pid p = {2, 0.5f, 0.001f, 0, 0, -10, 10};
  float v = 0, s = 0;
  for (int t = 0; t < 600000; t++) {
    float x = (t & 255) * 0.01f - v;
    for (int k = 0; k < 4; k++) x = biquad(&f[k], x);
    v += pid(&p, x) * 0.01f; v *= 0.999f; s = s * 0.99f + v;
  }
  printf("%.6f %.6f\n", v, s);
  return 0;
}
