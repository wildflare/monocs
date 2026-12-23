#!/usr/bin/env python3
# 浮動小数点の試験を生成する: 同じ計算をまとめる・ループの合流をまたいで使い回す・レジスタを割り当てる前の並べ替え・
# 書き込みを stp にまとめる（ir_cse.c・ir_presched.c・ir_rec.c）。分岐・入れ子のループ・配列と構造体の読み書き（重なる
# 引数）・丸めモードを変える呼び出し。GCC の -O0 -frounding-math と、積和にまとめない slimcc が同じ出力になること。
#   python3 fp_gen.py 乱数の種 [関数の数]
import random
import re
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 60
print("""#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
typedef struct { double x, y; float f, g; int n; double z; } S;
static unsigned long h = 1;
static void add(double d) { unsigned long u; if (d != d) d = 7; memcpy(&u, &d, 8); h = (h ^ u) * 1099511628211ul; h ^= h >> 29; }
static __attribute__((noinline)) void md(int k) { static const int m[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO}; fesetround(m[k & 3]); }
static double lim(double d) { return d != d || d > 1e6 || d < -1e6 ? 1.25 : d; }""")

V = ["a", "b", "c", "d", "e"]
F = ["f", "g"]


def mem(fl):
    i = r.choice(["i", "i", "i + 1", "i + 2", "j", "0"])
    if fl:
        return r.choice([f"w[{i}]", f"s[{i}].f", f"s[{i}].g", f"t[{i}].g"])
    return r.choice([f"p[{i}]", f"p[{i}]", f"q[{i}]", f"q[{i}]", f"s[{i}].x", f"s[{i}].y", f"s[{i}].z", f"t[{i}].x", f"t[{i}].z"])


class Gen:
    def __init__(self):
        self.pool = []

    def ex(self, d, fl):
        if self.pool and r.random() < 0.35:       # 前に出てきた式をもう 1 度
            c = [e for e, k in self.pool if k == fl]
            if c:
                return r.choice(c)
        if d == 0:
            return r.choice(F if fl else V) if r.random() < 0.65 else mem(fl) if r.random() < 0.7 else r.choice(["2", "0.5", "3", "0.1"])
        k = r.random()
        if k < 0.75:
            e = f"({self.ex(d - 1, fl)} {r.choice('++-*')} {self.ex(d - 1, fl)})"
        elif k < 0.82:
            e = f"({self.ex(d - 1, fl)} / {r.choice(['4', '-0.5', '3', '1024'])})"
        elif k < 0.88:
            x = self.ex(d - 1, fl)
            e = f"{'sqrtf' if fl else 'sqrt'}({x} * {x} + 1)"
        elif k < 0.94:
            e = f"(-{self.ex(d - 1, fl)})"
        else:
            e = f"(double){self.ex(d - 1, True)}" if not fl else f"(float){self.ex(d - 1, False)}"
        if not re.search(r"[a-g]|\[", e.replace("double", "").replace("float", "").replace("sqrt", "")):
            return r.choice(F if fl else V)       # 定数だけの式は、丸めモードに関係なくコンパイルのときに計算する（GCC も）
        self.pool.append((e, fl))
        self.pool = self.pool[-6:]
        return e

    def st(self, d, loop):
        k = r.random()
        fl = r.random() < 0.25
        if k < 0.42:
            v = r.choice(F if fl else V)
            e = self.ex(r.randint(1, 3), fl)
            return f"{v} = lim({e});" if r.random() < 0.6 else f"{v} = {e};"
        if k < 0.62:
            return f"{mem(fl)} = {self.ex(r.randint(0, 2), fl)};"
        if k < 0.68:
            m = r.choice(["s", "t"])
            i = r.choice(["i", "j"])
            return " ".join(f"{m}[{i}].{x} = {self.ex(1, x == 'f' or x == 'g')};" for x in r.sample(["x", "y", "f", "g", "z"], 3))
        if k < 0.72 and loop:
            return f"md({r.choice(['i', 'j', '1', '0'])});"
        if d == 0:
            return f"{r.choice(V)} += {self.ex(1, False)};"
        if k < 0.88:
            els = f" else {{ {self.body(d - 1, loop)} }}" if r.random() < 0.5 else ""
            return f"if ({self.ex(1, False)} {r.choice(['<', '>', '<=', '>='])} {self.ex(1, False)}) {{ {self.body(d - 1, loop)} }}{els}"
        x = self.ex(1, False)
        return f"for (int k{d} = 0; k{d} < {r.randint(2, 5)} && {x} < 50; k{d}++) {{ {self.body(d - 1, True)} }}"

    def body(self, d, loop):
        return " ".join(self.st(d, loop) for _ in range(r.randint(1, 5 if d else 3)))


for n in range(nfn):
    g = Gen()
    print(f"""static __attribute__((noinline)) double f{n}(double *p, double *q, float *w, S *s, S *t, int n, double a, double b) {{
  double c = 1, d = a, e = b; float f = 2, g = a; int j = 1;
  for (int i = 0; i < n; i++) {{ {g.body(2, True)} j = (j + 3) & 7; a = lim(a); b = lim(b); c = lim(c); d = lim(d); e = lim(e); f = lim(f); g = lim(g); }}
  md(0); return a + b * c - d + e * f + g;
}}""")
print("""static _Alignas(16) double B[400];
static void fill(int k) { unsigned v = k * 77 + 5; for (int i = 0; i < 400; i++) { v = v * 1103515245u + 12345; B[i] = (int)(v >> 20) / 64.0 - 30; }
  for (int i = 200; i < 400; i++) { v = v * 1103515245u + 12345; ((float *)B)[i * 2] = (v >> 24) / 8.0f; ((float *)B)[i * 2 + 1] = (v >> 26) / 4.0f; } }
#define RUN(N) for (int k = 0; k < 6; k++) { fill(k); int o = k * 3 % 5; add(f##N(B + 8, B + 8 + (k & 1 ? 40 : o), (float *)(B + 210), (S *)(B + 100), (S *)(B + 100 + (k & 2 ? 60 : o * 5)), 4 + k, 1.5 + k, k - 2)); md(0); for (int i = 0; i < 400; i++) add(lim(B[i])); } printf(#N " %016lx\\n", h); h = 1;
int main(void) {""")
for n in range(nfn):
    print(f"  RUN({n})")
print("}")
