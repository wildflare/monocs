#!/usr/bin/env python3
# 添字を定数だけずらした読み書き（w[i - 15] など。ir_strength.c の ir_sr_offsets）、反転した入力・分配のまとめ（ir_fuse.c の
# ir_fold_not・ir_fold_distrib）、値の入れ替わるループの写しの置き場所（ir_outssa.c の ir_place_edge_copies）の試験を生成する
# （2026-12-23。run.sh の 8u）。
#
#   python3 offset_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 100
TY = ["int", "unsigned", "unsigned char", "signed char", "short", "unsigned short", "long", "unsigned long"]
IX = ["int", "int", "int", "long", "unsigned", "unsigned char", "short"]
SV = ["unsigned", "unsigned", "unsigned long", "unsigned char", "unsigned short"]   # 符号つきはあふれうるので使わない


def expr(vs, d):
    if d == 0 or r.random() < .15:
        return r.choice(vs)
    k = r.randint(0, 8)
    a, b, c = (expr(vs, d - 1) for _ in range(3))
    x = r.choice(vs)
    o = r.choice("^|")
    return [f"({a} & ~{b})", f"(~{a} {r.choice('&|^')} {b})", f"(({x} & {a}) {o} ({x} & {b}))",
            f"(({a} & {x}) {o} ({x} & {b}) {o} ({a} & {b}))", f"({a} ^ {b})", f"((unsigned){a} + {b})",
            f"({a} >> {r.randint(1, 7)})", f"((unsigned long){a} << {r.randint(1, 7)})", f"(({a} & 1) | ({b} & 1) << 1 ? {c} : !{x})"][k]


def func(k):
    ty, ix, st = r.choice(TY), r.choice(IX), r.choice([1, 1, 1, 2, 3])
    nv = r.randint(1, 6)
    vs = [f"v{j}" for j in range(nv)]
    s = f"static unsigned long f{k}({ty} *p, int n, unsigned long x) {{\n"
    for j, v in enumerate(vs):
        s += f"    {r.choice(SV)} {v} = x >> {j * 5};\n"
    # 符号なしの添字では負の側にずらさない（2^32 で回って配列の外になる）
    off = lambda: r.choice(([] if ix == "unsigned" else [-16, -15, -7, -2, -1]) + [0, 0, 1, 2, 3, 9, 20, 70])
    down = r.random() < .25 and ix not in ("unsigned", "unsigned char")
    ref = lambda: f"(unsigned long)p[i {'+' if (o := off()) >= 0 else '-'} {abs(o)}]"
    b = []
    for _ in range(r.randint(1, 4)):
        t = r.randint(0, 3)
        if t == 0:
            b.append(f"{ref().replace('(unsigned long)', '')} = {expr(vs, 2)};")
        elif t == 1:
            b.append(f"{r.choice(vs)} ^= {' + '.join(ref() for _ in range(r.randint(1, 5)))};")
        elif t == 2:
            b.append(f"if ({r.choice(vs)} & 1) {r.choice(vs)} += {ref()};")
        else:
            b.append(f"{r.choice(vs)} = {expr(vs + ['(' + ref() + ')'], 2)};")
    if r.random() < .5:
        b.append("{ unsigned long t = " + expr(vs, 2) + "; " + " ".join(f"{vs[j]} = {vs[j - 1]};" for j in range(nv - 1, 0, -1)) +
                 f" {vs[0]} = t + {ref()}; }}")
    if r.random() < .15:
        b.append(f"if ({r.choice(vs)} == 77) break;")
    h = f"for ({ix} i = n; i > 0; i -= {st})" if down else f"for ({ix} i = 0; i < n; i += {st})"
    s += f"    {h} {{\n        " + "\n        ".join(b) + "\n    }\n"
    return s + "    return " + " * 31 + ".join(f"(unsigned long){v}" for v in vs) + ";\n}\n"


print("#include <stdio.h>\n#include <string.h>")
tys = []
for k in range(N):
    f = func(k)
    print(f)
    tys.append(f.split("(", 1)[1].split(" *p", 1)[0])
print("int main(void) {\n    static const int ns[] = {0, 1, 2, 7, 40, 100};")
for k, ty in enumerate(tys):
    print(f"""    for (int t = 0; t < 6; t++) {{
        {ty} a[200]; unsigned h = 0;
        for (int i = 0; i < 200; i++) a[i] = ({ty})(i * 2654435761ul >> 7);
        unsigned long v = f{k}(a + 20, ns[t], 0x9e3779b97f4a7c15ul * (t + 1));
        for (unsigned i = 0; i < sizeof a; i++) h = h * 31 + ((unsigned char *)a)[i];
        printf("{k} %d %lx %x\\n", t, v, h);
    }}""")
print("    return 0;\n}")
