#!/usr/bin/env python3
"""命令を順に解釈するループ（docs/slimcc-codegen.md の 55）の試験を作る: 値が多くてレジスタが足りない switch のループ、case の後の
合流、16 バイトの構造体の受け渡し、戻らない呼び出し、定数を渡す static の関数、同じメンバーの読み直し。
使い方: interp_gen.py [種] > x.c（GCC と slimcc で同じ出力になるはず）"""
import random, sys

R = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
print('''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { unsigned long a; long b; } P;
typedef struct { char *base; int top, lim; long pad; P last; } S;
static unsigned long acc;
__attribute__((noinline)) static P mk(unsigned long a, long b) { P p = {a * 3 + 1, b ^ 5}; return p; }
__attribute__((noinline)) static P mix(P x, P y) { P p = {x.a + y.b, x.b - y.a}; acc += p.a; return p; }
__attribute__((noinline)) static int kind(P x) { return (x.a ^ x.b) & 15; }
__attribute__((noinline)) static unsigned long note(unsigned long v) { acc = acc * 31 + v; return acc >> 7; }
__attribute__((noinline, noreturn)) static void die(const char *m, int n) { printf("die %s %d %lu\\n", m, n, acc); exit(0); }
static unsigned long pick(unsigned long v, int how, int k) {
  switch (how) { case 0: return v + k; case 1: return v * k; case 2: return v >> (k & 31); case 3: return v ^ (unsigned)k; default: return note(v) + k; }
}
static int take(S *s, int n) {
  int need = ((n + 7) / 8) * 8 + 8, r = s->top - need;
  if (r < s->lim) { s->top = 4000; r = s->top - need; note(r); }
  s->top = r;
  *(int *)(s->base + r) = n;
  return r;
}
static long peek(S *s, int d) {
  int *p = (int *)(s->base + s->top);
  if (*(int *)(s->base + s->top) > d) return p[0] + s->top;
  return *(int *)(s->base + s->top) - d;
}
''')
NF = 5
for f in range(NF):
    ni, npairs, nd = R.randint(5, 13), R.randint(0, 3), R.randint(0, 2)
    iv = ["v%d" % i for i in range(ni)]
    ty = {v: R.choice(["int", "unsigned", "long", "unsigned long", "short", "unsigned char"]) for v in iv}
    pv = ["p%d" % i for i in range(npairs)]
    dv = ["d%d" % i for i in range(nd)]
    def u(v): return "(unsigned long)" + v
    def e(d=2):
        k = R.randrange(9) if d else R.randrange(3)
        if k < 2: return u(R.choice(iv))
        if k == 2: return str(R.randint(0, 300)) + "ul"
        if k == 3: return "(unsigned long)op->x"
        if k == 4 and pv: return R.choice(pv) + ".a"
        if k == 5: return "pick(%s, %d, %d)" % (e(d - 1), R.randrange(5), R.randint(1, 40))
        if k == 6: return "(unsigned long)peek(s, %d)" % R.randint(0, 40)
        return "(%s %s %s)" % (e(d - 1), R.choice("+-*^&|"), e(d - 1))
    def st(d=2):
        k = R.randrange(15)
        if k < 4: v = R.choice(iv); return "%s = (%s)(%s);" % (v, ty[v], e())
        if k == 4: v, w = R.choice(iv), R.choice(iv); return "{ unsigned long t = %s; %s = (%s)%s; %s = (%s)t; }" % (v, v, ty[v], w, w, ty[w])
        if k == 5 and pv: return "%s = mix(%s, %s);" % (R.choice(pv), R.choice(pv), R.choice(pv))
        if k == 6 and pv: return "%s = mk(%s, (long)(%s));" % (R.choice(pv), e(1), e(1))
        if k == 7 and pv: return "if (!kind(%s)) %s = mk(%s, 3);" % (R.choice(pv), R.choice(pv), e(1))
        if k == 8: return "note(%s);" % e(1)
        if k == 9: v = R.choice(iv); return "%s = (%s)take(s, %d);" % (v, ty[v], R.choice([4, 16, 24, 40]))
        if k == 10: return "if ((%s & 0xffff) == %d) die(\"f%d\", %d);" % (e(1), R.randint(0, 65535), f, R.randint(0, 99))
        if k == 11 and d: return "if (%s & %d) { %s } else { %s }" % (e(1), R.choice([1, 2, 8, 64]), st(d - 1), st(d - 1))
        if k == 12 and d: return "for (int i = 0; i < (int)(op->x & 7); i++) { %s }" % st(0)
        if k == 13 and dv: v = R.choice(dv); return "%s = %s * 0.5 + (double)(int)(%s);" % (v, R.choice(dv), R.choice(iv))
        if k == 14 and dv: return "if (%s > %d.0) %s = -%s * 0.25;" % (R.choice(dv), R.randint(-50, 50), R.choice(dv), R.choice(dv))
        return "s->last.b += (long)(%s); s->pad ^= s->last.b + s->top;" % e(1)
    ncase = R.randint(5, 16)
    print("struct op%d { unsigned char code; int x; };" % f)
    print("__attribute__((noinline)) static unsigned long run%d(struct op%d *ops, int n, S *s, long a0, unsigned a1) {" % (f, f))
    for v in iv: print("  %s %s = (%s)(%s);" % (ty[v], v, ty[v], R.choice(["a0", "a1", "0", "1", "a0 + a1", "n"])))
    for v in pv: print("  P %s = mk(a1, %d);" % (v, R.randint(0, 9)))
    for v in dv: print("  double %s = %d.5;" % (v, R.randint(0, 9)))
    print("  struct op%d *op = ops; int steps = 0, rc = 0;" % f)
    print("  for (;; op++) {\n    if (op >= ops + n) { op = ops; if (++rc > 3) break; }\n    if (++steps > 600) goto out;\n    switch (op->code) {")
    for c in range(ncase):
        print("    case %d: %s" % (c, " ".join(st() for _ in range(R.randint(1, 4)))))
        k = R.randrange(10)
        if k < 6: print("      break;")
        elif k == 6: print("      continue;")
        elif k == 7: print("      if (%s & 1) goto next; break;" % R.choice(iv))
        elif k == 8: print("      if (rc > 1 && (%s & 127) == 9) goto out; break;" % R.choice(iv))
        else: print("      /* 落ちる */;")
    print("    default: %s break;" % st())
    if R.random() < .7: print("    next: %s" % st())
    else: print("    next:;")
    print("    }\n  }\nout:;\n  unsigned long h = steps;")
    for v in iv: print("  h = h * 1000003 + (unsigned long)%s;" % v)
    for v in pv: print("  h = h * 1000003 + %s.a * 7 + (unsigned long)%s.b;" % (v, v))
    for v in dv: print("  { double t = %s; unsigned long b; if (t != t) t = 1; memcpy(&b, &t, 8); h = h * 1000003 + b; }" % v)
    print("  return h + acc + (unsigned long)s->pad + s->top;\n}")
print("int main(void) {\n  static long mem[600];\n  S s = {(char *)mem, 4000, 64, 0, {1, 2}};\n  unsigned seed = %d;" % R.randint(1, 1 << 30))
for f in range(NF):
    print("  for (int t = 0; t < 6; t++) {\n    struct op%d ops[24];\n    for (int i = 0; i < 24; i++) { seed = seed * 1103515245 + 12345; ops[i].code = (seed >> 16) %% 18; ops[i].x = (int)seed >> 9; }" % f)
    print("    printf(\"%d %%d %%lu\\n\", t, run%d(ops, 24, &s, (long)seed * 77, seed ^ 0x5a5a));\n  }" % (f, f))
print("  return 0;\n}")
