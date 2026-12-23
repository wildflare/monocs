#!/usr/bin/env python3
# ループのベクトル化（ir_vec*.c）の試験を生成する: 選ぶ形（?: と if）、条件付きの合計・数える形、比較の値、ループの中で変わらない
# メモリの値（構造体のメンバー・大域変数。書き込みと重なることもある）。float には NaN・-0・無限大も入れる。
# GCC と slimcc（ベクトル化あり・なし）で同じ出力になることを確かめる（run.sh の 8n。-fno-strict-aliasing で）。
#
#   python3 vec_cond.py 乱数の種 [関数の数]

import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 120
T = {"u8": "unsigned char", "s8": "signed char", "u16": "unsigned short", "s16": "short", "u32": "unsigned", "s32": "int",
     "f32": "float"}
SIZE = {"u8": 1, "s8": 1, "u16": 2, "s16": 2, "u32": 4, "s32": 4, "f32": 4}
out = []
plain = False     # 読むのは [i] だけ（条件付きの読み出しも、必ず読むものと同じ場所になる）


def elem(ps, fp=False, off=True):
    c = [n for n, t in ps if (t == "f32") == fp]
    return f"{r.choice(c)}[i{r.choice(['', '', '', '', ' + 1', ' + 4']) if off and not plain else ''}]" if c else None


def ival(ps, tmps):
    k = r.random()
    if k < 0.6:
        x = elem(ps)
        if x:
            return x
    if k < 0.7 and tmps:
        return r.choice(tmps)
    if k < 0.82:
        return r.choice(["m->k", "m->b", "Gk", "m->s"])
    if k < 0.9:
        return r.choice(["a", "c", "(int)i"])
    return str(r.choice([0, 1, -1, 7, 100, 127, 200, 255, 300]))


def fval(ps):
    x = elem(ps, True)
    return x if x and r.random() < 0.7 else r.choice(["m->f", "g", "0.0f", "1.0f", "-g"])


def cmp1(ps, tmps):
    op = r.choice(["<", ">", "<=", ">=", "==", "!="])
    if r.random() < 0.3 and elem(ps, True):
        return f"{elem(ps, True)} {op} {fval(ps)}"
    x, y = ival(ps, tmps), ival(ps, tmps)
    k = r.random()
    if k < 0.15:
        return f"{x}"
    if k < 0.25:
        return f"!{x}"
    if k < 0.35:
        return f"({x} & {r.choice([1, 4, 128, 255])}) {op} {r.choice([0, 1, 4])}"
    if k < 0.5:
        return f"(unsigned){x} {op} (unsigned){y}"
    return f"{x} {op} {y}"


def cond(ps, tmps):
    k = r.random()
    a = cmp1(ps, tmps)
    if k < 0.6:
        return a
    b = cmp1(ps, tmps)
    if k < 0.75:
        return f"{a} && {b}"
    if k < 0.9:
        return f"{a} || {b}"
    return f"!({a} && {b})"


def isel(ps, tmps):
    def arm():
        x = ival(ps, tmps)
        return r.choice([x, x, x, f"(int)((unsigned){x} + {ival(ps, tmps)})", f"({x} ^ {ival(ps, tmps)})", f"(int)-(unsigned){x}"])
    if r.random() < 0.15:
        return f"({cond(ps, tmps)})"
    return f"({cond(ps, tmps)} ? {arm()} : {arm()})"


def gen(k):
    fam = r.choice([["u8"], ["u8", "s8"], ["s16", "u16"], ["s32"], ["s32", "u8"], ["f32"], ["f32", "s32"], list(T)])
    ps = [(n, r.choice(fam)) for n in "pqst"[:r.randint(2, 4)]]
    iv = r.choice(["int", "int", "long"])
    body, tmps, reds, decl = [], [], [], []
    # 条件付きの読み出しを「必ず読む」ものにする
    global plain
    plain = r.random() < 0.8
    if plain:
        fs = [f"({n}[i] > 0)" if t == "f32" else f"(unsigned){n}[i]" for n, t in ps]
        decl.append("unsigned z = 0;")
        body.append(f"z += {' + '.join(fs)}{r.choice(['', ' + (m->k ^ m->b ^ m->s) + (m->f > 0) + Gk'])};")
        reds.append("z")
    for s in range(r.randint(1, 3)):
        z = r.random()
        if z < 0.2:
            t = r.choice(["int", "unsigned", "short", "unsigned char"])
            c = cond(ps, tmps)
            body.append(f"{t} t{s} = {ival(ps, tmps)};")
            body.append(f"if ({c}) t{s} = {ival(ps, tmps)};" + (f" else t{s} = {ival(ps, tmps)};" if r.random() < 0.3 else ""))
            tmps.append(f"t{s}")
        elif z < 0.5:
            v = f"r{s}"
            reds.append(v)
            decl.append(f"unsigned {v} = {r.randint(0, 9)};")
            c = cond(ps, tmps)
            x = ival(ps, tmps)
            body.append(r.choice([f"if ({c}) {v}++;", f"if ({c}) {v} += {x};", f"{v} += {c.split(' && ')[0].split(' || ')[0].lstrip('!(')} ? 1 : 0;"
                                  if "(" not in c else f"{v} += ({c}) ? 1 : 0;", f"{v} += ({c});",
                                  f"if ({c}) {{ {v} += {x}; }} else {v} -= {ival(ps, tmps)};",
                                  f"if ({c}) {{ if ({cond(ps, tmps)}) {v} += 3; {v}++; }}"]))
        else:
            n, t = r.choice(ps)
            d = f"{n}[i{r.choice(['', '', '', ' + 1', ' + 6'])}]"
            if t == "f32":
                c = cond(ps, tmps)
                body.append(r.choice([f"{d} = {c} ? {fval(ps)} : {fval(ps)};", f"if ({c}) {d} = {fval(ps)}; else {d} = {fval(ps)};",
                                      f"{d} = {fval(ps)} * m->f;", f"{d} = -{fval(ps).lstrip('-')};"]))
            else:
                c = cond(ps, tmps)
                body.append(r.choice([f"{d} = {isel(ps, tmps)};", f"{d} = {isel(ps, tmps)};", f"{d} = (unsigned){d} + {isel(ps, tmps)};",
                                      f"if ({c}) {d} = {ival(ps, tmps)}; else {d} = {ival(ps, tmps)};", f"{d} = {ival(ps, tmps)} + m->k;"
                                      .replace(" + m->k", " ^ m->k")]))
    if not any("[" in b.split("=")[0] and not b.startswith(("if", "int", "uns", "short")) for b in body) and len(reds) == 0:
        n, t = ps[0]
        body.append(f"{n}[i] = {isel(ps, tmps) if t != 'f32' else fval(ps)};")
    bound = r.choice(["n", "n", "m->n"])
    params = ", ".join(f"{T[t]} *{n}" for n, t in ps)
    out.append(f"__attribute__((noinline)) unsigned f{k}({params}, struct M *m, {iv} lo, {iv} n, int a, signed char c, float g) {{\n"
               f"  {' '.join(decl)}\n  for ({iv} i = lo; i < {bound}; i++) {{ {' '.join(body)} }}\n"
               f"  return {' * 31u + '.join(reds) or '0'};\n}}")
    c = [f"static void c{k}(void) {{", "  static const short of[][5] = {"]
    for _ in range(12):
        near = r.random() < 0.5
        ofs = [r.choice([0, 0, 4, 8, 12, 16, 20, 32, 60, 64]) if near else j * 400 + 4 * r.randint(0, 3) for j in range(4)]
        # m は、離れているか、書き込みのすぐ近く・中
        ofs.append(r.choice([3000, 3000, 3000, r.choice(ofs) + 4 * r.randint(-10, 24)]))
        c.append("    {" + ", ".join(map(str, ofs)) + "},")
    c.append("  };\n  static const unsigned char cnt[] = {0, 1, 7, 8, 9, 16, 17, 31, 33, 47, 70};")
    args = ", ".join(f"({T[t]} *)(B + 64 + of[j][{i}])" for i, (n, t) in enumerate(ps))
    c.append(f"  for (int j = 0; j < 12; j++) for (int c = 0; c < 11; c++) {{ fill(j * 13 + c, {int(any(t == 'f32' for _, t in ps))}); "
             f"struct M *m = (struct M *)(B + 64 + of[j][4]); m->k = j * 5 - 20; m->n = cnt[c] + j % 2; m->b = j * 40; m->f = 1.5f - j; m->s = j * 99 - 500; "
             f"Gk = j * 9; h = h * 33 + f{k}({args}, m, j % 3, cnt[c] + j % 2, j * 7919 - 30000, j * 23 + c, 2.0f - j); sum(); }}")
    c.append(f'  printf("f{k} %016lx\\n", h); }}')
    out.append("\n".join(c))


print("#include <stdio.h>\nstatic unsigned long h = 1;\nstatic _Alignas(16) unsigned char B[8192];")
print("struct M { int k; unsigned char n, b; float f; short s; };   // n は書き換わっても 255 まで\nint Gk;")
print("static void fill(int s, int fp) { unsigned v = s * 31 + 7; for (int i = 0; i < 8192; i += 1) "
      "{ v = v * 1103515245u + 12345; B[i] = s % 5 == 4 ? (v >> 16 & 1 ? 255 : 128) : v >> 16; }\n"
      "  static const unsigned sp[] = {0x7fc00000, 0x80000000, 0, 0x7f800000, 0xff800000, 0x3f800000};\n"
      "  if (fp) for (int i = 0; i < 2048; i += 1) { v = v * 1103515245u + 12345; unsigned w = v >> 16; "
      "float f = (int)(w % 200 - 100) * 0.125f; ((unsigned *)B)[i] = w % 7 ? (union { float f; unsigned u; }){f}.u : sp[w % 6]; } }")
print("static void sum(void) { const unsigned *u = (const unsigned *)B; "
      "for (int i = 0; i < 2048; i++) { unsigned x = u[i]; if ((x & 0x7fffffff) > 0x7f800000) x = 0x7fc00000; h = (h ^ x) * 1099511628211ul; } }")
for k in range(nfn):
    gen(k)
print("\n".join(out))
print("int main(void) {")
for k in range(nfn):
    print(f"  c{k}();")
print("}")
