// float・double だけの構造体（HFA）をメンバーごとの値にする（2026-12-22）: 受け渡し・代入・初期化・合流・共用体で
// 整数と読み替える・番地が漏れる・呼び出しをまたぐ・入れ子・配列のメンバーが、GCC と同じ結果か
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { float x, y, z; } V3;
typedef struct { double x, y; } D2;
typedef struct { double m[4]; } D4;
typedef struct { float f; } F1;
typedef struct { D2 a, b; } Seg;
typedef struct { float v[5]; } F5;      // HFA ではない（5 個）
typedef struct { float f; int i; } FI;   // 混ざる
typedef union { float f[2]; double d; } UM;  // HFA ではない
typedef union { float f; float g[2]; } UF;   // HFA（2 個）
typedef union { float f[2]; uint64_t u; uint32_t w[2]; } UU;

static V3 add(V3 a, V3 b) { return (V3){a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 mul(V3 a, float k) { return (V3){a.x * k, a.y * k, a.z * k}; }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
__attribute__((noinline)) V3 cross(V3 a, V3 b) {
  return (V3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
__attribute__((noinline)) D2 cmul(D2 a, D2 b) { return (D2){a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x}; }
__attribute__((noinline)) D4 rot(D4 a) { return (D4){{a.m[3], a.m[0], a.m[1], a.m[2]}}; }
__attribute__((noinline)) F1 one(F1 a) { return (F1){a.f + 1}; }
__attribute__((noinline)) Seg seg(D2 a, Seg s, D2 b) { return (Seg){{a.x + s.b.x, a.y}, {b.x, b.y - s.a.y}}; }
// v0〜v7 に入りきらない引数はスタック
__attribute__((noinline)) V3 many(V3 a, V3 b, V3 c, V3 d) { return add(add(a, b), mul(add(c, d), 2)); }
__attribute__((noinline)) void touch(V3 *p) { p->y = -p->y; }
__attribute__((noinline)) V3 pick(int c, V3 a, V3 b) { V3 r; if (c & 1) r = a; else r = b; if (c & 2) r.z = 9; return r; }
__attribute__((noinline)) V3 swap(V3 a, V3 b, int n) { for (int i = 0; i < n; i++) { V3 t = a; a = b; b = t; a.x += 1; } return a; }
__attribute__((noinline)) uint32_t bits(float f) { UU u; u.u = 0; u.f[0] = f; return u.w[0] ^ u.w[1]; }
__attribute__((noinline)) UF uf(UF a) { UF r = a; r.f += r.g[1]; return r; }
__attribute__((noinline)) FI fi(FI a) { FI r = a; r.i += (int)r.f; r.f *= 2; return r; }
__attribute__((noinline)) float idx(V3 a, int i) { return ((float *)&a)[i]; }
__attribute__((noinline)) V3 fromint(void) { V3 r; uint32_t u = 0x3fc00000; memcpy(&r.x, &u, 4); r.y = 2; r.z = 3; return r; }
__attribute__((noinline)) F5 f5(F5 a) { F5 b = a; b.v[4] += b.v[0]; return b; }
static V3 g = {1, 2, 3}, tab[4];

static void p3(const char *s, V3 v) { printf("%s %a %a %a\n", s, v.x, v.y, v.z); }

int main(void) {
  V3 a = {1.5f, -2.25f, 3}, b = {.y = 4}, z = {0};
  p3("add", add(a, b)); p3("mul", mul(a, 0.1f)); printf("dot %a\n", dot(a, g));
  p3("cross", cross(a, g)); p3("many", many(a, b, g, a)); p3("zero", z);
  D2 c = {1, 0};
  for (int i = 0; i < 9; i++) c = cmul(c, (D2){1.5, -0.5}); // 積和にまとめても同じ値になる数
  printf("cmul %a %a\n", c.x, c.y);
  D4 r = {{1, 2, 3, 4}};
  for (int i = 0; i < 5; i++) r = rot(r);
  printf("rot %g %g %g %g one %g\n", r.m[0], r.m[1], r.m[2], r.m[3], one(one((F1){2})).f);
  Seg s = seg((D2){1, 2}, (Seg){{3, 4}, {5, 6}}, (D2){7, 8});
  printf("seg %g %g %g %g\n", s.a.x, s.a.y, s.b.x, s.b.y);
  touch(&a); p3("touch", a);
  for (int i = 0; i < 4; i++) p3("pick", pick(i, a, g));
  for (int i = 0; i < 4; i++) p3("swap", swap(a, g, i));
  printf("bits %08x %08x\n", bits(1.0f), bits(-0.0f));
  UF u = uf((UF){.g = {1, 2}}); printf("uf %g %g\n", u.g[0], u.g[1]);
  UM m = {.d = 2.0}, m2 = m; printf("um %g\n", m2.f[1]);
  FI q = fi((FI){2.5f, 7}); printf("fi %g %d\n", q.f, q.i);
  printf("idx %g %g %g\n", idx(a, 0), idx(a, 1), idx(a, 2));
  p3("fromint", fromint());
  printf("f5 %g\n", f5((F5){{1, 2, 3, 4, 5}}).v[4]);
  // 配列の要素・自分への代入・NaN の中身・volatile
  for (int i = 0; i < 4; i++) { tab[i] = mul(g, i); tab[i] = tab[i]; }
  tab[0] = add(tab[1], tab[(int)tab[2].x]); p3("tab", tab[0]);
  uint32_t nan = 0x7fa12345, back; V3 n = {0}; memcpy(&n.z, &nan, 4); V3 n2 = n; memcpy(&back, &n2.z, 4);
  printf("nan %08x\n", back);
  volatile V3 vv = {1, 2, 3}; vv.x += 1; V3 vc = vv; p3("vol", vc);
  // 同じ式の中で 2 つの戻り値、続けて呼ぶ
  p3("nest", cross(cross(a, g), cross(g, (V3){sqrtf(2), 0, 1})));
  return 0;
}
