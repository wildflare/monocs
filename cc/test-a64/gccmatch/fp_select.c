// 浮動小数点の選択（fcsel）、fmov の即値、v0〜v7 を値に使うとき（呼び出しの引数の入れ替えなど。2026-12-28）
#include <math.h>
#include <stdio.h>
#define NI __attribute__((noinline))
static NI float clampf(float x, float lo, float hi) { if (x < lo) x = lo; if (x > hi) x = hi; return x; }
static NI double maxd(double a, double b) { return a > b ? a : b; }
static NI double nanmax(double a, double b) { return !(a <= b) ? a : b; }
static NI float zero(float x) { if (x < 0) x = 0; return x; }
static NI float seli(int k, float a, float b) { return k & 4 ? a : b; }
static NI float selc(int k) { return k > 2 ? 1.0f : -0.25f; }
static NI int intbyf(float x, int a, int b) { return x >= 1 ? a : b; }
static NI double two(double a, double b, double *q) { double r = a, s = b; if (a < b) { r = b; s = a; } *q = s; return r; }
static NI double f6(double a, double b, double c, double d, double e, double f) { return a + b * 2 + c * 4 + d * 8 + e * 16 + f * 32; }
static NI double swap6(double a, double b, double c, double d, double e, double f) { return f6(b, c, d, e, f, a) - f6(b, a, d, c, f, e) * f6(a, b, c, d, e, f); }
static NI double mix(int i, double a, long j, float b, int k, double c) { return i * a + j * b + k * c; }
static NI double mixcall(double a, float b, double c, int i, int j, int k) { return mix(j, c, k, (float)a, i, b) + mix(k, b, i, b, j, a); }
static NI double loopcall(const double *p, int n, double (*f)(double, double)) { double s = 0, t = 1; for (int i = 0; i < n; i++) { double u = p[i] * 0.5; s = f(s, u) + t; t = t * 0.75 + u; } return s * t; }
static NI double many(const double *p) { double a = p[0], b = p[1], c = p[2], d = p[3], e = p[4], f = p[5], g = p[6], h = p[7], i = p[8], j = p[9], k = p[10], l = p[11], m = p[12], n = p[13], o = p[14], q = p[15], r = p[16], s = p[17], t = p[18], u = p[19], v = p[20], w = p[21], x = p[22], y = p[23], z = p[24], A = p[25], B = p[26], C = p[27], D = p[28], E = p[29], F = p[30], G = p[31];
  double S = 0; for (int I = 0; I < 5; I++) { S = S * a + b * c - d * e + f * g - h * i + j * k - l * m + n * o - q * r + s * t - u * v + w * x - y * z + A * B - C * D + E * F - G; a += b; b -= c; c += d * 0.125; d = e - f; e = f + g; g = h - i; } return S + a + b + c + d + e + f + g + h + i + j + k + l + m + n + o + q + r + s + t + u + v + w + x + y + z + A + B + C + D + E + F + G; }
typedef struct { float x, y, z; } V;
static NI V cross(V a, V b) { return (V){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static NI float vs(V a, float k, V b) { V c = cross(b, a), d = cross(c, b); return c.x * k + d.y - d.z * c.y; }
static NI double sq(double a, double b, double c) { double r = sqrt(b), s = sqrt(a); return r * c + s * b + a; }
static double add(double a, double b) { return a + b; }
#define P(...) printf("%.17g ", (double)(__VA_ARGS__))
int main(void) {
  static const float v[] = {-3, -0.0f, 0, 0.5f, 1, 2.75f, 9, NAN, INFINITY, -INFINITY};
  double q, p[32];
  for (int i = 0; i < 32; i++) p[i] = (i * 37 % 32 - 13) * 0.21875;
  for (int i = 0; i < 10; i++) {
    for (int j = 0; j < 10; j++) { P(clampf(v[i], v[j], 5)); P(maxd(v[i], v[j])); P(nanmax(v[i], v[j])); P(seli(i + j, v[i], v[j])); P(two(v[i], v[j], &q)); P(q); P(intbyf(v[i], i, j)); }
    P(zero(v[i])); P(selc(i)); puts("");
  }
  P(swap6(1, 2, 3, 4, 5, 6)); P(mixcall(1.5, 2.5f, 3.5, 4, 5, 6)); P(loopcall(p, 32, add)); P(loopcall(p, 32, maxd)); P(many(p));
  P(vs((V){1, 2, 3}, 0.5f, (V){-4, 5, 0.25f})); P(sq(2, 3, 5));
  P(31.0 * p[3]); P(p[4] * 0.125); P(p[5] * 0.1328125f); P(p[6] - 1.9375); P(p[7] + 32); P(p[8] * 0.0625); P(p[9] * -17.0f); P(p[9] / 1.03125);
  puts("");
}
