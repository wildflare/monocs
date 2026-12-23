#!/usr/bin/env python3
# ループのベクトル化（ir_vec*.c）の試験を生成する: 飛び飛びの並び（RGB の画素・座標の組など。ld2〜ld4・st2〜st4）と、
# 1 回に 2 以上増えるループ。使わない要素、その場での書き換え、続いた番地の配列との組み合わせ、重なる配列。
# GCC と slimcc（ベクトル化あり・なし）で同じ出力になることを確かめる（run.sh の 8n。-fno-strict-aliasing で）。
#
#   python3 vec_stride.py 乱数の種 [関数の数]

import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 120
T = {"u8": "unsigned char", "s16": "short", "u16": "unsigned short", "s32": "int", "f32": "float", "f64": "double"}
SIZE = {"u8": 1, "s16": 2, "u16": 2, "s32": 4, "f32": 4, "f64": 8}
out = []


def gen(k):
    fam = r.choice([["u8"], ["u8"], ["u8", "s16"], ["s16", "u16"], ["s32"], ["f32"], ["f32", "s32"], ["f64"]])
    step = r.choice([1, 1, 1, 1, 2, 3, 4])
    iv = r.choice(["int", "int", "long", "unsigned long"])
    arr = []       # 名前、型、並びの数、書き方（0: 添字、1: 構造体）
    for n in "pqst"[:r.randint(2, 4)]:
        t = r.choice(fam)
        m = r.choice([1, 2, 3, 3, 4]) if step == 1 else step if r.random() < 0.8 else 1
        arr.append((n, t, m, r.random() < 0.35 and m > 1 and step == 1))

    def at(a, c):
        n, t, m, st = a
        if step > 1:
            return f"{n}[i{f' + {c}' if c else ''}]"
        if m == 1:
            return f"{n}[i{r.choice(['', '', ' + 2'])}]"
        if st:
            return f"((struct S{m}_{t} *){n})[i].{'xyzw'[c]}"
        return r.choice([f"{n}[i * {m} + {c}]", f"{n}[{m} * i + {c}]", f"({n} + {m} * i)[{c}]"])

    def val(d, seen):
        a = r.choice(arr)
        c = r.randrange(max(a[2], 1))
        if (a[0], c) in seen:
            return "c"
        x = at(a, c)
        if d == 0 or r.random() < 0.3:
            return x if a[1] in ("f32", "f64") else f"(unsigned){x}"
        y = val(d - 1, seen)
        if any(b[1][0] == "f" for b in arr):
            return f"({x} {r.choice('+-*')} {y})" if fam[0][0] == "f" and len(fam) == 1 else x
        return r.choice([f"((unsigned){x} {r.choice(['+', '-', '*', '^', '&'])} {y})", f"(((unsigned){x} * 77 + {y} * 150) >> 8)",
                         f"((unsigned){x} + {y})"])

    body, seen, reds, decl = [], set(), [], []
    for s in range(r.randint(1, 2)):
        a = r.choice(arr)
        if any(x[0] == a[0] for x in seen):
            continue
        if r.random() < 0.2 and a[1][0] != "f":
            decl.append(f"unsigned r{s} = 1;")
            reds.append(f"r{s}")
            body.append(f"r{s} += {at(a, r.randrange(a[2]))};")
            continue
        cs = list(range(a[2]))
        r.shuffle(cs)
        if r.random() < 0.1:
            cs = cs[:-1] or cs      # 全部には書かない（ベクトルにしない）
        for c in cs:
            seen1 = seen if r.random() < 0.9 else set()
            v = val(1, seen1)
            while a[1] == "s32" and any(b[1] == "f32" and b[0] in v for b in arr):    # 範囲の外の float → int は未定義動作
                v = val(1, seen1) if r.random() < 0.9 else "c"
            body.append(f"{at(a, c)} {r.choice(['=', '=', '=', '^=' if a[1] == 's32' and 'f32' not in fam else '+=' if a[1] != 's32' else '='])} {v};")
            seen.add((a[0], c))
    if not body:
        body.append(f"{at(arr[0], 0)} = c;")
    params = ", ".join(f"{T[t]} *{n}" for n, t, m, st in arr)
    cty = "float" if fam == ["f32"] else "double" if fam == ["f64"] else "int"
    out.append(f"__attribute__((noinline)) unsigned f{k}({params}, {iv} lo, {iv} n, {cty} c) {{\n"
               f"  {' '.join(decl)}\n  for ({iv} i = lo; i < n; i += {step}) {{ {' '.join(body)} }}\n"
               f"  return {' * 31u + '.join(reds) or '0'};\n}}")
    c = [f"static void c{k}(void) {{", "  static const short of[][4] = {"]
    for j in range(12):
        near = r.random() < 0.5
        c.append("    {" + ", ".join(str(8 * r.choice([0, 0, 1, 2, 3, 6, 8, 16]) if near else j2 * 3000 + 8 * r.randint(0, 3))
                                    for j2 in range(4)) + "},")
    c.append("  };\n  static const unsigned char cnt[] = {0, 1, 3, 4, 5, 8, 9, 16, 17, 18, 33, 50, 70};")
    args = ", ".join(f"({T[t]} *)(B + 64 + of[j][{i}])" for i, (n, t, m, st) in enumerate(arr))
    c.append(f"  for (int j = 0; j < 12; j++) for (int c = 0; c < 13; c++) {{ fill(j * 13 + c, {2 if 'f64' in fam else int('f32' in fam)}); "
             f"h = h * 33 + f{k}({args}, j % 3, cnt[c] * {step} + j % 4, j + 2); sum({2 if 'f64' in fam else 1}); }}")
    c.append(f'  printf("f{k} %016lx\\n", h); }}')
    out.append("\n".join(c))


print("#include <stdio.h>\nstatic unsigned long h = 1;\nstatic _Alignas(16) unsigned char B[16384];")
for t in T:
    print(f"struct S2_{t} {{ {T[t]} x, y; }}; struct S3_{t} {{ {T[t]} x, y, z; }}; struct S4_{t} {{ {T[t]} x, y, z, w; }};")
print("static void fill(int s, int fp) { unsigned v = s * 31 + 7; for (int i = 0; i < 16384; i += 1) "
      "{ v = v * 1103515245u + 12345; B[i] = v >> 16; }\n"
      "  if (fp == 1) for (int i = 0; i < 4096; i += 1) { v = v * 1103515245u + 12345; ((float *)B)[i] = (int)(v >> 16 & 255) * 0.25f - 20; }\n"
      "  if (fp == 2) for (int i = 0; i < 2048; i += 1) { v = v * 1103515245u + 12345; ((double *)B)[i] = (int)(v >> 16 & 255) * 0.25 - 20; } }")
print("static void sum(int fp) { const unsigned *u = (const unsigned *)B; "
      "for (int i = 0; i < 4096; i++) { unsigned x = u[i]; h = (h ^ x) * 1099511628211ul; } }")
for k in range(nfn):
    gen(k)
print("\n".join(out))
print("int main(void) {")
for k in range(nfn):
    print(f"  c{k}();")
print("}")
