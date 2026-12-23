#!/usr/bin/env python3
# if の合流の後の小数の計算を前に寄せる（ir_presched.c の ir_hoist_joins）・まっすぐ続くブロックをつなぐ（ir_simplify.c の
# ir_merge_blocks）・小さな関数を呼ぶ小さなループを全部開く、の試験を生成する（2026-12-23。run.sh の 8x）。
# 積和にまとめる所は GCC と違うので、どちらも -ffp-contract=off で比べる。
#
#   python3 join_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 60


def func(k):
    T = r.choice(["float", "float", "double"])
    S = "f" if T == "float" else ""
    names = ["x", "y", "z"]
    lits = ["0.5", "1.25", "3.0", "-0.75", "2.0"]

    def load():
        a = r.choice(["a", "a", "b", "g" + S, "w->m", "w->n"])
        if a.startswith("w->"):
            return a + f"[{r.randint(0, 3)}]"
        return f"{a}[{r.choice(['i & 7', 'n & 7', str(r.randint(0, 7))])}]"

    def expr(d, vs):
        if d == 0:
            return r.choice(vs) if r.random() < .55 else load() if r.random() < .8 else r.choice(lits) + S
        o = r.choice(["+", "-", "*", "*", "+"])
        e = f"({expr(d - 1, vs)} {o} {expr(d - 1, vs)})"
        q = r.random()
        if q < .07:
            return f"sqrt{S}(fabs{S}({e}))"
        if q < .14:
            return f"sq{S}({e})"
        if q < .19:
            return f"({e} / {r.choice(['2.0', '3.0', '1.5'])}{S})"
        return e

    def act(vs):
        s = []
        for _ in range(r.randint(1, 3)):
            q = r.randint(0, 11)
            if q < 3:
                s.append(f"best = {expr(1, vs)};")
            elif q < 5:
                s.append(f"id = {r.randint(0, 9)};")
            elif q == 5:
                s.append(f"{load()} = {expr(1, vs)};")
            elif q == 6:
                s.append(f"*q = {r.randint(0, 9)};")
            elif q == 7:
                s.append(f"touch(&n);")
            elif q == 8:
                s.append(f"if (best > {r.choice(lits)}{S}) {{ {load()} = best; }} else id++;")
            elif q == 9:
                s.append(f"for (int j = 0; j < n; j++) best = best * 0.5{S} + {load()};")
            elif q == 10:
                s.append(r.choice(["return best;", "goto out;", "break;"]))
            else:
                s.append(f"*p = {expr(1, vs)};")
        return " ".join(s)

    b = []
    for m in range(r.randint(2, 5)):
        vs = names + [f"v{j}" for j in range(m)] + ["best"] * (r.random() < .4)
        b.append(f"{T} v{m} = {expr(3, vs)};")
        if r.random() < .5:
            b.append(f"v{m} = v{m} * {r.choice(names)} - {expr(1, vs)};")
        c = r.choice([f"v{m} > 0", f"v{m} < best", f"v{m} >= 1.5{S} && best > v{m}", "id & 1", f"!(v{m} > 0) || id > 3"])
        vs.append(f"v{m}")
        b.append(f"if ({c}) {{ {act(vs)} }}" + (f" else {{ {act(vs)} }}" if r.random() < .3 else ""))
    body = "\n        ".join(b)
    hi = r.choice(["4", "3", "8", "2", "n"])
    return T, S, f"""static {T} f{k}({T} *a, {T} *b, {T} *p, int *q, struct W{S} *w, int n, {T} x, {T} y, {T} z) {{
    {T} best = 1e6{S};
    int id = 0;
    for (int i = 0; i < {hi}; i++) {{
        {body}
    }}
out:
    return best + id;
}}
"""


print("""#include <math.h>
#include <stdio.h>
#include <string.h>
static float gf[8];
static double g[8];
struct Wf { float m[4]; int k; float n[4]; };
struct W { double m[4]; int k; double n[4]; };
static float sqf(float v) { return v * v; }
static double sq(double v) { return v * v; }
__attribute__((noinline)) static void touch(int *p) { *p ^= 1; }
""")
ts = []
for k in range(N):
    T, S, f = func(k)
    print(f)
    ts.append((T, S))
print("static unsigned long hash(const void *p, int n, unsigned long h) { const unsigned char *c = p; while (n--) h = h * 0x100000001b3 ^ *c++; return h; }")
print("int main(void) {")
for k, (T, S) in enumerate(ts):
    print(f"""    for (int t = 0; t < 12; t++) {{
        {T} a[8], b[8], p = 1; int q = t, n = t % 5; struct W{S} w = {{0}};
        for (int i = 0; i < 8; i++) a[i] = ((i * 7 + t * 5) % 13 - 6) * 0.375{S}, b[i] = ((i * 5 + t * 3) % 11 - 5) * 0.625{S}, g{S}[i] = (i - t) * 0.25{S};
        for (int i = 0; i < 4; i++) w.m[i] = i * 0.5{S} - 1, w.n[i] = 2 - i;
        {T} v = f{k}(a, t & 1 ? a : b, t & 2 ? &a[t & 7] : t & 4 ? &g{S}[1] : &p, &q, &w, n, (t - 5) * 0.3{S}, (4 - t) * 0.7{S}, t * 0.11{S});
        unsigned long h = hash(a, sizeof a, hash(b, sizeof b, hash(g{S}, sizeof g{S}, hash(&w, sizeof w, q))));
        printf("{k} %d %lx %a %a\\n", t, v == v && p == p ? h : 0, v == v ? (double)v : 0, p == p ? (double)p : 0);
    }}""")
print("    return 0;\n}")
