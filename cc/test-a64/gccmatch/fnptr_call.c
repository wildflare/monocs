// 関数ポインタの呼び出し: ポインタの入ったレジスタと、引数を置くレジスタの重なり（2026-12-27）
#include <stdio.h>
typedef struct { long a, b; } P;
typedef struct { float x, y, z; } V;
typedef struct { long a[5]; } Big;
#define N __attribute__((noinline)) static
N long f0(void) { return 7; }
N long f1(long a) { return a * 3; }
N long f2(long a, long b) { return a * 5 - b; }
N long f8(long a, long b, long c, long d, long e, long f, long g, long h) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h; }
N long f9(long a, long b, long c, long d, long e, long f, long g, long h, long i) { return f8(a, b, c, d, e, f, g, h) * 9 + i; }
N long fp(P p, long k) { return p.a * k + p.b; }
N long fv(V v, long k) { return (long)(v.x + v.y * 2 + v.z * 3) + k; }
N Big fb(long k) { Big b = {{k, k + 1, k + 2, k + 3, k + 4}}; return b; }
long (*volatile v0)(void) = f0; long (*volatile v1)(long) = f1; long (*volatile v2)(long, long) = f2;
typedef struct { long (*g0)(void); long (*g1)(long); long (*g2)(long, long); long (*g8)(long, long, long, long, long, long, long, long);
  long (*g9)(long, long, long, long, long, long, long, long, long); long (*gp)(P, long); long (*gv)(V, long); Big (*gb)(long); } T;
N long t0(long (*f)(void)) { return f() + 1; }
N long t1(long a, long (*f)(long)) { return f(a) + a; }
N long t1b(long (*f)(long), long a) { return f(a) + a; }
N long t2(long a, long b, long (*f)(long, long)) { return f(b, a); }
N long t2b(long (*f)(long, long), long a, long b) { return f(a, b) + f(b, a); }
N long t8(T *t, long a) { return t->g8(a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7); }
N long t9(long a, T *t) { return t->g9(8, 7, 6, 5, 4, 3, 2, 1, a); }
N long tp(T *t, P p) { return t->gp(p, 3) + t->gp((P){p.b, p.a}, 4); }
N long tv(long k, T *t, V v) { return t->gv(v, k); }
N long tb(long k, T *t) { Big b = t->gb(k); return b.a[0] + b.a[4]; }
N long tl(long (*f)(void), int n) { long s = 0; for (int i = 0; i < n; i++) s += f() * i; return s; }
int main(void) {
  T t = {f0, f1, f2, f8, f9, fp, fv, fb};
  printf("%ld %ld %ld %ld %ld\n", t0(f0), t1(4, f1), t1b(f1, 5), t2(1, 2, f2), t2b(f2, 3, 4));
  printf("%ld %ld %ld %ld %ld %ld\n", t8(&t, 2), t9(5, &t), tp(&t, (P){2, 3}), tv(9, &t, (V){1, 2, 3}), tb(6, &t), tl(f0, 5));
  printf("%ld %ld %ld\n", v0(), v1(v0()), v2(v1(2), v0()));
  return 0;
}
