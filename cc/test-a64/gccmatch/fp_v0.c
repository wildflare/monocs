// 呼び出しの結果・return する値・引数を v0〜v7 のまま使う所（ir_fpfix.c。2026-12-23）。
// slimcc は noinline を見ないので、展開されないよう volatile の関数ポインタから呼ぶ
#include <math.h>
#include <stdio.h>
#include <string.h>
#define F static
static double G;
F double id(double x) { return x; }
static double (*volatile p_id)(double x) = id;
F float idf(float x) { return x; }
static float (*volatile p_idf)(float x) = idf;
F double two(double a, double b) { return a * 10 + b; }
static double (*volatile p_two)(double a, double b) = two;
// 結果が 2 つ重なる: t はまだ使うのに、返す r も v0 に置きたい
F double lap1(double x) { double t = p_id(x), r = t + 1; G = t * 3; return r; }
static double (*volatile p_lap1)(double x) = lap1;
F double lap2(double x) { double t = p_id(x), r = t + 1; G = t; G += r; return r; }
static double (*volatile p_lap2)(double x) = lap2;
F double lap3(double x, double y) { double r = y * 2; G = x; return r; }          // 引数 x が v0 に残っている
static double (*volatile p_lap3)(double x, double y) = lap3;
F double lap4(double x, double y) { double r = x + y, s = r * x; G = r - x; return s; }
static double (*volatile p_lap4)(double x, double y) = lap4;
// 間に sqrt の呼び出し（負の数）・memcpy・ほかの呼び出し
F double sq1(double x, double y) { double t = p_id(x), q = sqrt(y); return t + (q == q ? q : 100); }
static double (*volatile p_sq1)(double x, double y) = sq1;
F double sq2(double x, double y) { double q = sqrt(y); return x + (q == q ? q : 100); }  // 引数を残せない
static double (*volatile p_sq2)(double x, double y) = sq2;
F double cp1(double x) { char a[200], b[200]; memset(a, (int)x, 200); double t = p_id(x); memcpy(b, a, 200); return t + b[199]; }
static double (*volatile p_cp1)(double x) = cp1;
F double ca1(double x) { double t = p_id(x), u = p_id(t + 1); return t * 100 + u; }
static double (*volatile p_ca1)(double x) = ca1;
// 引数の順番: 結果を 2 つ目の引数に、同じ値を両方に
F double ar1(double x) { double t = p_id(x); return p_two(5, t); }
static double (*volatile p_ar1)(double x) = ar1;
F double ar2(double x) { double t = p_id(x); return p_two(t, t); }
static double (*volatile p_ar2)(double x) = ar2;
F double ar3(double x) { return p_two(p_id(x), 7); }
static double (*volatile p_ar3)(double x) = ar3;
F double ar4(double x, double y) { return p_two(y, x); }
static double (*volatile p_ar4)(double x, double y) = ar4;
F float mix(float a, double b, int c, float d) { return d - a + (float)b * c; }
static float (*volatile p_mix)(float a, double b, int c, float d) = mix;
F double cv(float a) { float t = p_idf(a); double d = t; return d / 2; }
static double (*volatile p_cv)(float a) = cv;
F double loop(double a, double b) { while (a < b) a = a * 2 + 1; return a; }
static double (*volatile p_loop)(double a, double b) = loop;
F double br(double a, double b) { if (a > b) return b; double t = p_id(a); if (t < 0) return -t; return t; }
static double (*volatile p_br)(double a, double b) = br;
int main(void) {
  for (int i = -4; i < 6; i++) {
    double x = i, y = 3 - i * 2;
    printf("%g %g ", p_lap1(x), G); printf("%g %g ", p_lap2(x), G); printf("%g %g ", p_lap3(x, y), G); printf("%g %g\n", p_lap4(x, y), G);
    printf("%.6g %.6g %g %g\n", p_sq1(x, y), p_sq2(x, y), p_cp1(x), p_ca1(x));
    printf("%g %g %g %g %g %g %g %g\n", p_ar1(x), p_ar2(x), p_ar3(x), p_ar4(x, y), p_mix(x, y, i, 2), p_cv(x), p_loop(x + 5, 40), p_br(x, y));
  }
}
