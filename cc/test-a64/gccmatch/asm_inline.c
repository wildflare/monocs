// インラインアセンブリのある小さな static の関数の展開（2026-12-23。ir_gen.c の ir_asm_inlinable）: 出力・入力・入出力・メモリの
// オペランド、clobber、浮動小数点、条件の中とループの中、同じ関数を何度も、展開した関数の中の展開、メモリの書き込みとの順番
#include <stdio.h>
#include <stdint.h>

static inline long add3(long a, long b) { long r; __asm__("add %0, %1, %2" : "=r"(r) : "r"(a), "r"(b)); return r + 3; }
static inline unsigned rev32(unsigned x) { __asm__("rev %w0, %w0" : "+r"(x)); return x; }
static inline void put(long *p, long v) { __asm__ volatile("str %1, %0" : "=m"(*p) : "r"(v)); }
static inline long get(const long *p) { long v; __asm__ volatile("ldr %0, %1" : "=r"(v) : "m"(*p)); return v; }
static inline void barrier(void) { __asm__ volatile("dmb ish" ::: "memory"); }
static inline double fadd1(double a, double b) { double r; __asm__("fadd %d0, %d1, %d2" : "=w"(r) : "w"(a), "w"(b)); return r; }
static inline long clob(long a) { long r; __asm__("mov x1, %1\n\tadd %0, x1, #1" : "=&r"(r) : "r"(a) : "x1", "cc"); return r; }
static inline int imm(int a) { int r; __asm__("add %w0, %w1, %2" : "=r"(r) : "r"(a), "i"(7)); return r; }
static inline long twice(long a) { return add3(add3(a, a), clob(a)); }
static inline uint64_t tls(void) { uint64_t v; __asm__ volatile("mrs %0, tpidr_el0" : "=r"(v)); return v; }
static inline long locals(long a) { long t[4] = {a, a + 1, a + 2, a + 3}; put(&t[2], a * 5); barrier(); return t[0] + t[2] + get(&t[3]); }
static inline int parity(long a, long b, long c, long d, long e, long f) {
  long r;
  __asm__("eor %0, %1, %2\n\tadd %0, %0, %3" : "=&r"(r) : "r"(a + b), "r"(c + d), "r"(e * f));
  return (int)(r & 0xffff);
}

__attribute__((noinline)) static long many(long a, long b, long c, long d, long e, long f, long g, long h) {
  long s = 0;
  for (int i = 0; i < 20; i++) {
    s += add3(a, i) * b - add3(c, s & 15);
    if (i & 1)
      s ^= rev32((unsigned)s) + twice(d);
    else
      s += clob(e) + imm((int)f);
    s += parity(a, b, c, d, i, g) + h;
  }
  return s + a + b + c + d + e + f + g + h;
}

static long g[8];
__attribute__((noinline)) static long order(long n) {
  long s = 0;
  for (long i = 0; i < n; i++) {
    g[i & 7] = i;
    barrier();
    put(&g[(i + 1) & 7], s);
    s += g[i & 7] + g[(i + 1) & 7] + get(&g[(i + 2) & 7]);
    g[(i + 1) & 7] += 2;
  }
  return s;
}

__attribute__((noinline)) static double fp(double a, int n) {
  double s = a;
  for (int i = 0; i < n; i++)
    s = fadd1(s * 0.5, a + i) + (i & 1 ? fadd1(a, i) : 0);
  return s;
}

int main(void) {
  printf("%ld\n", many(1, 2, 3, 4, 5, 6, 7, 8));
  printf("%ld\n", many(-9, 100, 7, 123456789, 1L << 40, -6, 70, 8));
  printf("%ld\n", order(50));
  printf("%.12f\n", fp(1.25, 9));
  printf("%ld %x %d\n", locals(11), rev32(0x12345678), imm(35));
  printf("%d\n", tls() == tls());
  return 0;
}
