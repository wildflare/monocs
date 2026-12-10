// _Complex（2026-12-11）: 演算・inf と NaN・変換・定数・初期化子・__real__ と __imag__・
// 可変長引数が GCC と同じになること。値は %a で（ビットまで比べる）
#include <stdarg.h>
#include <stdio.h>

typedef float _Complex cf;
typedef double _Complex cd;
typedef long double _Complex cl;

#define P(z) printf("%s: %a %a\n", #z, (double)__real__(z), (double)__imag__(z))
#define PL(z) printf("%s: %La %La\n", #z, (long double)__real__(z), (long double)__imag__(z))

// 定数（大域・静的な変数の初期化子）
cd g1 = 1.0 + 2.0i;
cd g2 = 3.5i;
cf g3 = 1.5f - 2.0if;
cd g4 = 2.0 * 1.0i;
cl g5 = 1.25L + 0.5Li;
cd g6 = -(1.0 + 2.0i);
cd g7 = ~(1.0 + 2.0i);
cd g8 = 5;
double g9 = (double)(3.0 + 4.0i);
cd g10 = __builtin_complex(1.0, -0.0);
cd g11 = (1.0 + 2.0i) * (3.0 + 4.0i);
cd g12 = (1.0 + 2.0i) / (4.0 + 0.0i);
cd garr[3] = {1.0, 2.0i, 3.0 + 3.0i};
struct S { int k; cf z; double t; } gs = {7, 1.0f + 1.0if, 2.5};

static cd vsum(int n, ...) {
  va_list ap;
  va_start(ap, n);
  cd s = 0;
  for (int i = 0; i < n; i++)
    s += va_arg(ap, cd);
  va_end(ap);
  return s;
}

static cf vsumf(int n, ...) {
  va_list ap;
  va_start(ap, n);
  cf s = 0;
  for (int i = 0; i < n; i++)
    s += va_arg(ap, cf);
  va_end(ap);
  return s;
}

static cd ident(cd z) { return z; }
static cf mulf(cf a, cf b) { return a * b; }
static cd muld(cd a, cd b) { return a * b; }
static cl mull(cl a, cl b) { return a * b; }
static cf divf(cf a, cf b) { return a / b; }
static cd divd(cd a, cd b) { return a / b; }
static cl divl(cl a, cl b) { return a / b; }

static int calls;
static cd side(cd z) { calls++; return z; }

int main(void) {
  P(g1); P(g2); P(g3); P(g4); PL(g5); P(g6); P(g7); P(g8); printf("g9 %a\n", g9);
  P(g10); P(g11); P(g12); P(garr[0]); P(garr[1]); P(garr[2]);
  printf("gs %d %a %a %a\n", gs.k, __real__ gs.z, __imag__ gs.z, gs.t);
  printf("sizes %zu %zu %zu align %zu %zu %zu\n", sizeof(cf), sizeof(cd), sizeof(cl),
         _Alignof(cf), _Alignof(cd), _Alignof(cl));

  volatile double one = 1.0, two = 2.0, three = 3.0, zero = 0.0;
  volatile double inf = one / zero, nan = zero / zero;
  cd a = one + two * 1.0i;   // (1, 2)
  cd b = three - one * 1.0i; // (3, -1)
  P(a + b); P(a - b); P(a * b); P(a / b); P(-a); P(+a); P(~a);
  P(a + 1); P(1 + a); P(a - 2.5); P(2.5 - a); P(a * 2); P(2 * a); P(a / 2); P(2 / a);
  P(a + 1.0f); P(a * 3u); P(a + (char)1);
  printf("eq %d %d %d %d %d\n", a == a, a == b, a != b, a == one + two * 1.0i, (a - a) == 0);
  printf("bool %d %d %d\n", (_Bool)a, (_Bool)(a - a), !(a - a));
  if (a) printf("if ok\n");
  if (!(a - a) && a) printf("logic ok\n");
  printf("cond %d\n", a ? 1 : 2);
  double d = a; int i = b; long long ll = a * b;
  printf("conv %a %d %lld\n", d, i, ll);

  // 型をまたぐ演算・変換
  cf fa = a;
  cl la = a;
  P(fa * fa); PL(la * la); PL(la / 3.0); P(fa + a); PL(fa + la);
  cd z = fa; P(z); z = la; P(z);
  cd c = one > 0 ? a : 5.0; P(c);
  c = one > 0 ? 5.0 : a; P(c);

  // 複合代入
  cd y = a;
  y += b; P(y); y -= 1; P(y); y *= b; P(y); y /= a; P(y); y *= 2; P(y); y /= 4.0f; P(y);
  double dd = 1.5;
  dd += a; printf("dd %a\n", dd);
  cd arr[2] = {a, b};
  int k = 0;
  arr[k++] *= 1.0i; P(arr[0]); printf("k %d\n", k);

  // __real__・__imag__（左辺値も）
  cd w = a;
  __real__ w = 10; __imag__ w *= 3; P(w);
  printf("ri %a %a %a\n", __real__ 2.0, __imag__ 2.0, __real__ (a * b));

  // 副作用は 1 回だけ
  calls = 0;
  cd s2 = side(a) * 2 + side(b) / side(a) - side(a);
  P(s2); printf("calls %d\n", calls);

  // inf・NaN（附属書 G: 無限大 × 0 でない数は無限大）
  cd zi = inf + one * 1.0i;
  cd zn = nan + nan * 1.0i;
  cd z0 = zero + zero * 1.0i;
  P(muld(zi, a)); P(muld(a, zi)); P(divd(a, z0)); P(divd(zi, a)); P(divd(a, zi));
  P(muld(__builtin_complex((double)inf, (double)nan), a));
  P(divd(__builtin_complex((double)inf, (double)nan), a));
  printf("nan %d\n", zn == zn);
  P(mulf(__builtin_complex((float)inf, 1.0f), __builtin_complex(0.5f, 0.0f)));
  P(divf(__builtin_complex(1.0f, 2.0f), __builtin_complex(0.0f, 0.0f)));
  P(divf(__builtin_complex(1e30f, 2e30f), __builtin_complex(3e-30f, 4e30f)));
  PL(mull(__builtin_complex((long double)inf, 1.0L), __builtin_complex(2.0L, 0.0L)));
  PL(divl(__builtin_complex(1.0L, 2.0L), __builtin_complex(3.0L, 7.0L)));
  P(divd(__builtin_complex(1e300, 1e300), __builtin_complex(1e-300, 1e300)));
  P(divd(__builtin_complex(1e-310, 3e-310), __builtin_complex(5e-310, 2e-310)));

  // 可変長引数と、構造体の中・関数の引数と戻り値
  P(vsum(3, a, b, ident(a * b)));
  P(vsumf(2, (cf)a, fa * 2));
  struct S st = {1, fa, 2.0};
  st.z += 1.0if;
  printf("st %a %a\n", __real__ st.z, __imag__ st.z);
  return 0;
}
