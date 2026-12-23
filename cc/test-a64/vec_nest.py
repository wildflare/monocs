#!/usr/bin/env python3
# ループのベクトル化（ir_vec_nest.c）の試験を生成する: 本体に数えるループを 1 つ含むループ（行列の掛け算の j、畳み込みなど）。
# 内側をまたぐ変数、行列の読み方（K の行・K の列）、内側が 0 回、重なる配列。
# GCC と slimcc（ベクトル化あり・なし）で同じ出力になることを確かめる（run.sh の 8n。-fno-strict-aliasing で）。
#
#   python3 vec_nest.py 乱数の種 [関数の数]

import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 120
T = {"u8": "unsigned char", "s16": "short", "s32": "int", "u32": "unsigned", "f32": "float", "f64": "double"}
out = []


def gen(k):
    et = r.choice(["f32", "f32", "f64", "f64", "s32", "u32", "s16", "u8"])
    fp = et[0] == "f"
    acc = T[et] if fp else r.choice(["int", "unsigned"])
    small = et in ("u8", "s16")
    iv = r.choice(["int", "int", "long"])
    kv = r.choice(["int", "int", "long"])

    def load():
        if r.random() < 0.15:
            return r.choice(["d[j + 1]", "d[j]", "d[j - 1]"])      # 書く配列のとなり
        a = r.choice("pq")
        return r.choice([f"{a}[k * w + j]", f"{a}[k * w + j]", f"{a}[j + k]", f"{a}[j]", f"{a}[k]", f"{a}[k * 2 + 1]", f"{a}[j + 1]",
                         f"{a}[(k + 1) * w + j]", f"{a}[w - k]", f"{a}[k + w]"])

    def term():
        x = load()
        y = r.choice([load(), load(), "c", "2"])
        op = "*" if not fp or r.random() < 0.8 else "+"
        e = f"{x} {op} {y}"
        if acc == "int":            # 符号つきのあふれを避ける
            if et == "s16":
                return f"(({x} >> 4) {op} ({y} >> 4))"
            return f"({e})" if small else f"(({x} & 1023) * ({y} & 15))"
        return f"((unsigned){x} {op} {y})" if acc == "unsigned" else f"({e})"

    inner = []
    two = r.random() < 0.25
    if r.random() < 0.3:
        inner.append(f"{acc} t = {term()}; s {r.choice(['+=', '+=', '-='])} t;")
    else:
        inner.append(f"s {r.choice(['+=', '+=', '+=', '-='])} {term()};")
    if two:
        inner.append(f"u += {term()};")
    init = r.choice(["0", "0", "c", "p[j]", "q[j]"])
    if acc == "int" and not small:
        init = "c"
    k0 = r.choice(["0", "0", "0", "1", "(int)c & 1"])
    cond = r.choice(["k < m", "k < m", "k < m", "k <= m", "m > k"])
    loop = f"for ({kv} k = {k0}; {cond}; k++) {{ {' '.join(inner)} }}"
    outside = r.random() < 0.2
    decl = f"{acc} s; " if outside else ""
    head = f"{'' if outside else acc + ' '}s = {init};" + (f" {acc} u = 1;" if two else "")
    direct = r.random() < 0.3 and not two and not outside
    if direct:                      # 書き込む場所に直接足す
        body = f"{r.choice(['d[j] = 0; ', ''])}for ({kv} k = {k0}; {cond}; k++) d[j] += {term() if fp or acc == 'unsigned' else 'p[k * w + j] & 7'};"
        decl = ""
    else:
        tail = r.choice(["d[j] = s;", "d[j] = s;", "d[j] = s;" if fp else "d[j] = s >> 3;", "d[j] += s;" if fp or acc == "unsigned" else "d[j] = s;"])
        if two:
            tail += " d[j] = d[j] + u;" if fp or acc == "unsigned" else " d[j] = u;"
        body = f"{head} {loop} {tail}"
    ret = "bits(s)" if outside and fp else "(unsigned)s" if outside else "0"
    if outside:
        decl = f"{acc} s = 0; "
    out.append(f"__attribute__((noinline)) unsigned f{k}({T[et]} *d, {T[et]} *p, {T[et]} *q, {iv} lo, {iv} n, {kv} m, {iv} w, "
               f"{T[et] if fp else 'int'} c) {{\n  {decl}for ({iv} j = lo; j < n; j++) {{ {body} }}\n  return {ret};\n}}")
    c = [f"static void c{k}(void) {{", "  static const short of[][3] = {"]
    for j in range(12):
        near = r.random() < 0.5
        base = r.choice([0, 0, 800, 1600])
        c.append("    {" + ", ".join(str(base + 8 * r.choice([0, 1, 2, 4, 6, 8, 16, 40]) if near else 5000 * x + 8 * r.randint(0, 3))
                                     for x in range(3)) + "},")
    c.append("  };\n  static const unsigned char cnt[] = {0, 1, 3, 4, 8, 9, 16, 17, 21, 33, 40};\n"
             "  static const signed char ms[] = {-1, 0, 1, 2, 5, 9};")
    args = ", ".join(f"({T[et]} *)(B + 64 + of[j][{i}])" for i in range(3))
    kind = {"f32": 1, "f64": 2}.get(et, 0)
    c.append(f"  for (int j = 0; j < 12; j++) for (int c = 0; c < 11; c++) {{ fill(j * 13 + c, {kind}); "
             f"h = h * 33 + f{k}({args}, j % 3, cnt[c] + j % 3, ms[(j + c) % 6], 12 + j * 2, j % 5 + 1); sum(); }}")
    c.append(f'  printf("f{k} %016lx\\n", h); }}')
    out.append("\n".join(c))


print("#include <stdio.h>\nstatic unsigned long h = 1;\nstatic _Alignas(16) unsigned char B[20480];")
print("static void fill(int s, int fp) { unsigned v = s * 31 + 7; for (int i = 0; i < 20480; i += 1) "
      "{ v = v * 1103515245u + 12345; B[i] = v >> 16; }\n"
      "  if (fp == 1) for (int i = 0; i < 5120; i += 1) { v = v * 1103515245u + 12345; ((float *)B)[i] = (int)(v >> 16 & 4095) * 0.37f - 700; }\n"
      "  if (fp == 2) for (int i = 0; i < 2560; i += 1) { v = v * 1103515245u + 12345; ((double *)B)[i] = (int)(v >> 16 & 4095) * 0.37 - 700; } }")
print("static unsigned bits(double d) { union { double d; unsigned u[2]; } x = {d}; return x.u[0] ^ x.u[1]; }")
print("static void sum(void) { const unsigned *u = (const unsigned *)B; "
      "for (int i = 0; i < 5120; i++) { unsigned x = u[i]; h = (h ^ x) * 1099511628211ul; } }")
for k in range(nfn):
    gen(k)
print("\n".join(out))
print("int main(void) {")
for k in range(nfn):
    print(f"  c{k}();")
print("}")
