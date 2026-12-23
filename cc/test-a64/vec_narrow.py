#!/usr/bin/env python3
# ループのベクトル化（ir_vec*.c）の試験を生成する: 1・2 バイトの要素（画像・音・文字）。型を混ぜた計算、ずらし、平均、最大・最小、
# 広げる・狭める変換、合計。配列はどれも 1 つのバイトの並びの中にあり、大きさの違う要素どうしも重なる。
# GCC と slimcc（ベクトル化あり・なし）で同じ出力になることを確かめる（run.sh の 8n。-fno-strict-aliasing で）。
#
#   python3 vec_narrow.py 乱数の種 [関数の数]

import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 120
T = {"u8": "unsigned char", "s8": "signed char", "u16": "unsigned short", "s16": "short", "u32": "unsigned", "s32": "int"}
SIZE = {"u8": 1, "s8": 1, "u16": 2, "s16": 2, "u32": 4, "s32": 4}
out = []


def leaf(ps, tmps, iv):
    k = r.random()
    if k < 0.75:
        n, t = r.choice(ps)
        off = r.choice(["", "", "", "", " + 1", " + 3", " + 8"])
        return f"{n}[{iv}{off}]", t
    if k < 0.82 and tmps:
        return r.choice(tmps)
    if k < 0.9:
        return r.choice([("a", "s32"), ("b", "u8"), ("c", "s16")])
    if k < 0.93:
        return f"(int){iv}", "s32"
    return str(r.choice([1, 2, 3, 7, 77, 128, 255, 256, 1000, 40000])), "s32"


def expr(ps, tmps, iv, d):
    """int か unsigned の値の式。符号つきのあふれは試験の側で -fwrapv にせず避ける（掛け算は unsigned か、狭い値どうし）"""
    if d == 0:
        x, t = leaf(ps, tmps, iv)
        return x if t != "s32" else f"(unsigned){x}"
    k = r.random()
    if k < 0.12:      # 平均
        x, y = narrow(ps, iv), narrow(ps, iv)
        return r.choice([f"(({x} + {y}) >> 1)", f"(({x} + {y} + 1) >> 1)", f"(({x} + {y}) / 2)", f"(({x} + {y} + 1) / 2)"])
    if k < 0.24:      # 混ぜる（画像の合成・ぼかし）
        x, y, z = narrow(ps, iv), narrow(ps, iv), narrow(ps, iv)
        return r.choice([f"(({x} * b + {y} * (255 - b)) >> 8)", f"(({x} + 2 * {y} + {z}) >> 2)",
                         f"(({x} * 77 + {y} * 150 + {z} * 29) >> 8)", f"(({x} * 3 + {y}) / 4)", f"(({x} - {y}) >> {r.randint(0, 9)})",
                         f"((int)((unsigned){x} * {y}) >> {r.choice([4, 8, 12, 16])})"])
    if k < 0.36:      # 最大・最小・範囲に収める
        x, y = narrow(ps, iv), narrow(ps, iv)
        o = r.choice(["<", ">", "<=", ">="])
        return r.choice([f"({x} {o} {y} ? {x} : {y})", f"({x} {o} {y} ? {y} : {x})", f"({x} + {y} > 255 ? 255 : {x} + {y})",
                         f"({x} - {y} < 0 ? 0 : {x} - {y})", f"({x} {o} 100 ? {x} : 100)"])
    if k < 0.5:       # ずらし
        x = expr(ps, tmps, iv, d - 1)
        s = r.randint(0, 31)
        return r.choice([f"((unsigned)({x}) >> {s})", f"((int)({x}) >> {s})", f"((unsigned)({x}) << {s % 17})"])
    if k < 0.62:      # 変換
        return f"({T[r.choice(list(T))]})({expr(ps, tmps, iv, d - 1)})"
    if k < 0.68:
        return f"({r.choice('-~')}(unsigned)({expr(ps, tmps, iv, d - 1)}))"
    op = r.choice(["+", "-", "*", "&", "|", "^", "+", "^"])
    return f"((unsigned)({expr(ps, tmps, iv, d - 1)}) {op} {expr(ps, tmps, iv, d - 1)})"


def narrow(ps, iv):
    c = [n for n, t in ps if SIZE[t] < 4]
    return f"{r.choice(c)}[{iv}{r.choice(['', '', '', ' + 1', ' + 2'])}]" if c else "b"


def gen(k):
    fam = r.choice([["u8"], ["u8"], ["u16"], ["s16"], ["u8", "u16"], ["u8", "s16", "s8"], ["u8", "s32"], ["s16", "s32"], list(T)])
    ps = [(n, r.choice(fam)) for n in "pqst"[:r.randint(2, 4)]]
    iv = r.choice(["int", "int", "long", "unsigned long"])
    body, tmps, reds, decl = [], [], [], []
    for s in range(r.randint(1, 3)):
        z = r.random()
        if z < 0.2:
            t = r.choice(["int", "unsigned", "unsigned char", "short"])
            e = expr(ps, tmps, "i", r.randint(1, 2))
            body.append(f"{t} t{s} = {e};")
            tmps.append((f"t{s}", "s32"))
        elif z < 0.45:
            v = f"r{s}"
            reds.append(v)
            if r.random() < 0.5:
                decl.append(f"unsigned {v} = {r.randint(0, 9)};")
                x, y = narrow(ps, "i"), narrow(ps, "i")
                e = r.choice([x, x, f"(unsigned){x} * {y}", f"({x} - {y})", f"({x} > {y} ? {x} : {y})", expr(ps, tmps, "i", 2)])
                body.append(r.choice([f"{v} += {e};", f"{v} += {e};", f"{v} -= {e};", f"{v} = {v} + {e};"]))
            else:
                t = r.choice(["int", "int", "unsigned"])
                decl.append(f"{t} {v} = {r.choice(['0', '-5', '300', 'p[0]', '100000', '-100000'])};")
                x = r.choice([narrow(ps, "i"), narrow(ps, "i"), f"({narrow(ps, 'i')} ^ {narrow(ps, 'i')})"])
                o = r.choice(["<", ">", "<=", ">="])
                body.append(r.choice([f"if ({x} {o} {v}) {v} = {x};", f"{v} = {x} {o} {v} ? {x} : {v};",
                                      f"{v} = {v} {o} {x} ? {v} : {x};"]))
        else:
            n, t = r.choice(ps)
            op = r.choice(["=", "=", "=", "=", "+=", "-=", "^=", "&=", "|=", ">>=", "<<="])
            e = str(r.randint(0, SIZE[t] * 8 - 1)) if op in (">>=", "<<=") else expr(ps, tmps, "i", r.randint(1, 3))
            if op == "<<=" and t[0] == "s":
                op = ">>="
            body.append(f"{n}[i{r.choice(['', '', '', '', ' + 1', ' + 5'])}] {op} {e};")
    if not any(b[1] == "[" for b in body) and not reds:
        body.append(f"p[i] = {expr(ps, tmps, 'i', 2)};")
    params = ", ".join(f"{T[t]} *{n}" for n, t in ps)
    out.append(f"__attribute__((noinline)) unsigned f{k}({params}, {iv} lo, {iv} n, int a, unsigned char b, short c) {{\n"
               f"  {' '.join(decl)}\n  for ({iv} i = lo; i < n; i++) {{ {' '.join(body)} }}\n"
               f"  return {' * 31u + '.join(f'(unsigned){v}' for v in reds) or '0'};\n}}")
    c = [f"static void c{k}(void) {{", "  static const short of[][4] = {"]
    for _ in range(12):
        near = r.random() < 0.6
        c.append("    {" + ", ".join(str(r.choice([0, 0, 1, 2, 4, 7, 8, 12, 15, 16, 20, 31, 32, 60, 64, 65]) if near else j * 400 + r.randint(0, 9))
                                    for j in range(4)) + "},")
    c.append("  };\n  static const unsigned char cnt[] = {0, 1, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 70};")
    args = ", ".join(f"({T[t]} *)(B + 64 + of[j][{i}] * {SIZE[t]} / {r.choice([1, 1, SIZE[t]])} / {SIZE[t]} * {SIZE[t]})"
                     for i, (n, t) in enumerate(ps))
    c.append(f"  for (int j = 0; j < 12; j++) for (int c = 0; c < 13; c++) {{ fill(j * 13 + c); "
             f"h = h * 33 + f{k}({args}, j % 3, cnt[c] + j % 2, j * 7919 - 30000, j * 23 + c, 3000 - j * 700); sum(); }}")
    c.append(f'  printf("f{k} %016lx\\n", h); }}')
    out.append("\n".join(c))


print("#include <stdio.h>\nstatic unsigned long h = 1;\nstatic _Alignas(16) unsigned char B[8192];")
print("static void fill(int s) { unsigned v = s * 31 + 7; for (int i = 0; i < 8192; i += 1) "
      "{ v = v * 1103515245u + 12345; B[i] = s % 5 == 4 ? (v >> 16 & 1 ? 255 : 128) : v >> 16; } }")
print("static void sum(void) { const unsigned long *u = (const unsigned long *)B; "
      "for (int i = 0; i < 1024; i++) h = (h ^ u[i]) * 1099511628211ul; }")
for k in range(nfn):
    gen(k)
print("\n".join(out))
print("int main(void) {")
for k in range(nfn):
    print(f"  c{k}();")
print("}")
