#!/usr/bin/env python3
# ループのベクトル化（ir_vec*.c）の試験を生成する。続いた番地の要素を読み書きするループを、いろいろな型・条件・ずれ・
# 重なり（同じ配列を少しずらして渡す）・回数で動かし、書き換わった配列の全部を足した指紋を出す。
# GCC と slimcc（ベクトル化あり・なし）で同じ出力になることを確かめる（run.sh の 8n）。
#
#   python3 vec_gen.py 乱数の種 [関数の数]

import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 120
SZ = {"int": 4, "unsigned": 4, "float": 4, "double": 8}
out = []


def expr(ty, leaves, d):
    if d == 0 or r.random() < 0.25:
        return r.choice(leaves)
    a, b = expr(ty, leaves, d - 1), expr(ty, leaves, d - 1)
    if ty in ("float", "double"):
        k = r.random()
        if k < 0.1:
            return f"(-{a})"
        return f"({a} {r.choice('+-*')} {b})"
    k = r.random()
    if ty == "int":     # 符号つきのあふれを避けて、計算は unsigned で
        if k < 0.1:
            return f"(int)(-(unsigned){a})"
        if k < 0.2:
            return f"(~{a})"
        return f"(int)((unsigned){a} {r.choice(['+', '-', '*', '&', '|', '^'])} (unsigned){b})"
    if k < 0.1:
        return f"(-{a})"
    if k < 0.2:
        return f"(~{a})"
    return f"({a} {r.choice(['+', '-', '*', '&', '|', '^'])} {b})"


def index(iv, ivty):
    k = r.random()
    if k < 0.55:
        return iv
    c = r.randint(1, 9)
    if k < 0.7:
        return f"{iv} + {c}"
    if k < 0.8 and ivty != "unsigned":
        return f"{iv} - {c} + 9"
    if k < 0.9:
        return f"m + {iv}" if ivty != "unsigned" else iv
    return f"m * 3 + {iv} + 1" if ivty != "unsigned" else iv


def ileaf(iv, ivty):
    return r.choice([f"x[{index(iv, ivty)}]", f"x[{iv}]", f"y[{index(iv, ivty)}]", "a", f"(int){iv}", "5"])


def gen_red(k):
    """整数の合計・最大・最小、int と float の変換、ループの変数の値"""
    ivty = r.choice(["int", "int", "long", "unsigned", "unsigned long"])
    sty = r.choice(["int", "unsigned"])
    u = r.random() < 0.3        # x・y の要素を unsigned に
    ety = "unsigned" if u else "int"
    body, res = [], []
    decl = []
    for s in range(r.randint(1, 3)):
        v = f"s{s}"
        z = r.random()
        l = [ileaf("i", ivty) for _ in range(3)]
        if z < 0.45:
            e = r.choice([f"(unsigned){l[0]}", f"(unsigned){l[0]} * (unsigned){l[1]}", f"(unsigned){l[0]} * {l[1]} + {l[2]}",
                          f"((unsigned){l[0]} ^ {l[1]})", f"(unsigned)(x[i] > y[i] ? x[i] : y[i])",
                          f"(unsigned)(x[i] <= a ? x[i] : a)"])
            ty = "unsigned"
            decl.append(f"unsigned {v} = {r.randint(0, 99)}u;")
            body.append(r.choice([f"{v} += {e};", f"{v} -= {e};", f"{v} = {v} + ({e});", f"{v} = ({e}) + {v};",
                                  f"{v} = {v} - ({e});"]))
            if r.random() < 0.2:
                body.append(f"{v} += (unsigned){l[2]};")
        elif z < 0.8:
            x = r.choice([f"x[{index('i', ivty)}]", "y[i]", "(x[i] ^ y[i])", "(x[i] & y[i])"])
            op = r.choice(["<", ">", "<=", ">="])
            decl.append(f"{ety} {v} = {r.choice(['x[0]', '0', 'a', '1000'])};")
            body.append(r.choice([f"if ({x} {op} {v}) {v} = {x};", f"if ({v} {op} {x}) {{ {v} = {x}; }}",
                                  f"{v} = {x} {op} {v} ? {x} : {v};", f"{v} = {x} {op} {v} ? {v} : {x};"]))
        else:
            decl.append(f"int {v} = 0;")
            body.append(r.choice([f"f[i] = x[i] * 0.25f + g[i];", f"f[{index('i', ivty)}] = (float)(int)i * g[i] - (float)y[i];",
                                  f"x[i] = (int)(G_float_q[i] * 3.0f);", f"y[i] = (unsigned)(G_float_q[i] * G_float_s[i] * G_float_s[i] * G_float_q[i]) + 1;",
                                  f"x[i] = (int)i * 3 + a;", f"y[i] = x[i] > y[i] ? x[i] : y[i];",
                                  f"f[i] = (float)(unsigned)x[i];"]))
        res.append(v)
    cond = r.choice(["i < n", "n > i"] + ([] if ivty.startswith("unsigned") else ["i <= n - 1"]))
    out.append(f"__attribute__((noinline)) unsigned f{k}({ety} *x, {ety} *y, float *f, float *g, {ivty} lo, {ivty} n, int m, "
               f"{ety} a) {{\n  {' '.join(decl)}\n  for ({ivty} i = lo; {cond}; i++) {{ {' '.join(body)} }}\n"
               f"  return {' * 31u + '.join(f'(unsigned){v}' for v in res)};\n}}")
    c = [f"static void c{k}(void) {{", "  static const signed char of[][4] = {"]
    for _ in range(12):
        o = [r.choice([0, 0, 1, 2, 3, 4, 5, 7, 8, 9, 60, 100]) for _ in range(4)]
        c.append("    {" + ", ".join(map(str, o)) + "},")
    c.append("  };\n  static const unsigned char cnt[] = {0, 1, 3, 7, 8, 9, 15, 16, 17, 23, 33, 40};")
    A = f"A_{ety}"
    c.append(f"  for (int j = 0; j < 12; j++) for (int c = 0; c < 12; c++) {{ fill(j + c); h = h * 33 + f{k}({A} + 8 + of[j][0], "
             f"{A} + 8 + of[j][1], A_float + 8 + of[j][2], A_float + 8 + of[j][3], j % 3, cnt[c] + j % 2, j & 1, "
             f"({ety})(j * 77 - 300)); sum(); }}")
    c.append(f'  printf("f{k} %016lx\\n", h); }}')
    out.append("\n".join(c))


def gen(k):
    if r.random() < 0.4:
        gen_red(k)
        return
    ty = r.choice(["int", "unsigned", "float", "float", "double"])
    ivty = r.choice(["int", "int", "long", "unsigned long", "unsigned"])
    bty = ivty if r.random() < 0.8 or ivty.startswith("unsigned") else r.choice(["int", "long"])
    npt = r.randint(1, 4)
    mode = r.choice(["ptr", "ptr", "ptr", "glob", "struct", "2d"])
    names = "pqst"[:npt]
    q = r.choice(["", "", "", "restrict "]) if False else ""
    params = ", ".join(f"{ty} *{q}{n}" for n in names)
    lines = [f"__attribute__((noinline)) void f{k}({params}, {ivty} lo, {bty} n, int m, {ty} a, {ty} b) {{"]

    def acc(n, idx):
        if mode == "glob" and n != "p":
            return f"G_{ty}_{n}[{idx}]"
        if mode == "struct" and n == "q":
            return f"S_{ty}.y[{idx}]"
        if mode == "struct" and n == "s":
            return f"(&S_{ty})->x[{idx}]"
        if mode == "2d" and n == "q":
            return f"M_{ty}[m][{idx}]"
        if mode == "2d" and n == "s":
            return f"M_{ty}[m + 1][{idx}]"
        return f"*({n} + {idx})" if r.random() < 0.2 else f"{n}[{idx}]"

    body = []
    tmps = []
    outside = []
    for s in range(r.randint(1, 3)):
        leaves = [acc(n, index("i", ivty)) for n in names] + ["a", "b"] + tmps
        leaves.append({"int": "7", "unsigned": "0x10001u", "float": "0.37f", "double": "1.25"}[ty])
        if r.random() < 0.3:
            leaves.append("(a * b)" if ty != "int" else "(a ^ b)")
        e = expr(ty, leaves, r.randint(1, 3))
        k2 = r.random()
        if k2 < 0.25:
            t = f"t{s}"
            if r.random() < 0.4:
                outside.append(t)
                body.append(f"{t} = {e};")
            else:
                body.append(f"{ty} {t} = {e};")
            tmps.append(t)
            continue
        dst = acc(r.choice(names), index("i", ivty))
        op = "="
        if r.random() < 0.3:
            op = r.choice(["+=", "-=", "*="]) if ty != "int" else r.choice(["^=", "|=", "&="])
        body.append(f"{dst} {op} {e};")
    if not any(("[" in b.split("=")[0] or "*" in b.split("=")[0]) and not b.startswith(ty) for b in body):
        body.append(f"p[i] = {tmps[-1]};")
    # 条件
    c = r.random()
    if c < 0.6:
        cond = "i < n"
    elif c < 0.75:
        cond = "n > i"
    elif c < 0.9 and not ivty.startswith("unsigned"):
        cond = "i <= n - 1"
    elif not ivty.startswith("unsigned"):
        cond = "i < n - m"
    else:
        cond = "i < n"
    inc = r.choice(["i++", "++i", "i += 1"])
    for t in outside:
        lines.append(f"  {ty} {t} = a;")
    lines.append(f"  {ivty} i;" if r.random() < 0.3 else "")
    decl = "" if lines[-1] else f"{ivty} "
    lines.append(f"  for ({decl}i = lo; {cond}; {inc}) {{ {' '.join(body)} }}")
    if not decl:
        lines.append("  last += (long)i;")
    for t in outside:
        lines.append(f"  p[0] = p[0] + {t};" if ty != "int" else f"  p[0] = p[0] ^ {t};")
    lines.append("}")
    out.append("\n".join(x for x in lines if x))
    # 呼び出し: ポインタは同じ配列の中の、少しずれた所
    calls = [f"static void c{k}(void) {{", f"  static const signed char of[][4] = {{"]
    for _ in range(14):
        z = r.random()
        o = [r.randint(0, 12) if z < 0.6 else r.choice([0, 0, 60, 120, 100]) for _ in range(4)]
        calls.append("    {" + ", ".join(map(str, o)) + "},")
    calls.append("  };")
    calls.append("  static const unsigned char cnt[] = {0, 1, 3, 4, 5, 7, 8, 9, 12, 15, 16, 17, 23, 33, 40};")
    args = ", ".join(f"A_{ty} + 8 + of[j][{i}]" for i in range(npt))
    va = {"int": "(int)(j * 7919), 13 - j", "unsigned": "j * 2654435761u, 77u + j", "float": "0.5f + j, 1.5f - j",
          "double": "0.3 + j, 1.1 - j"}[ty]
    calls.append(f"  for (int j = 0; j < 14; j++) for (int c = 0; c < 15; c++) {{ fill(j + c); "
                 f"f{k}({args}, j % 3, cnt[c] + j % 2, j & 1, {va}); sum(); }}")
    calls.append(f'  printf("f{k} %016lx %ld\\n", h, last); }}')
    out.append("\n".join(calls))


print("#include <stdio.h>\n#include <string.h>\nstatic unsigned long h = 1; static long last;")
for t in SZ:
    print(f"{t} A_{t}[400], M_{t}[3][72], G_{t}_q[72], G_{t}_s[72], G_{t}_t[72]; struct {{ int n; {t} x[72]; {t} y[72]; }} S_{t};")
print("static void fill(int s) { int v = s * 31 + 7;")
for t in SZ:
    for a, n in [(f"A_{t}", 400), (f"(&M_{t}[0][0])", 216), (f"G_{t}_q", 72), (f"G_{t}_s", 72), (f"G_{t}_t", 72),
                 (f"S_{t}.x", 72), (f"S_{t}.y", 72)]:
        e = {"int": "v", "unsigned": "(unsigned)v * 97u", "float": "v * 0.013f - 1.1f", "double": "v * 0.0037 - 0.9"}[t]
        print(f"  for (int i = 0; i < {n}; i += 1) {{ v = (v * 73 + 11) % 1009; {a}[i] = {e}; }}")
print("}\nstatic void mix(const void *p, int n) { const unsigned *u = p; for (int i = 0; i < n / 4; i++) "
      "{ unsigned x = u[i]; if ((x & 0x7f800000u) == 0x7f800000u) x = 0x7fc00000u; h = (h ^ x) * 1099511628211ul; } }")
print("static void mixd(const double *p, int n) { for (int i = 0; i < n; i++) { double d = p[i]; unsigned long x; "
      "if (d != d) d = 0.5; memcpy(&x, &d, 8); h = (h ^ x) * 1099511628211ul; } }")
print("static void sum(void) {")
for t in SZ:
    for a in (f"A_{t}", f"M_{t}", f"G_{t}_q", f"G_{t}_s", f"G_{t}_t", f"S_{t}.x", f"S_{t}.y"):
        print(f"  mixd((const double *){a}, sizeof {a} / 8);" if t == "double" else f"  mix({a}, sizeof {a});")
print("}")
for k in range(nfn):
    gen(k)
print("\n".join(out))
print("int main(void) {")
for k in range(nfn):
    print(f"  c{k}();")
print("}")
