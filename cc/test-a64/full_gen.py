#!/usr/bin/env python3
# 回数の決まった小さなループを全部開く（ir_unroll_full.c。2026-12-23）の試験を生成する。
# 型・向き・増やす量・比べ方（!= も）・回数 0〜10・入れ子・break・continue・return・ループの後で変数を使う形・本体で変数を
# 書き換える形（開かない）・float の合計で、GCC と slimcc の出力を比べる（run.sh の 8s）。
#
#   python3 full_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 100
RANGE = {"int": (-2**31, 2**31 - 1), "unsigned": (0, 2**32 - 1), "long": (-2**60, 2**60), "short": (-32768, 32767),
         "signed char": (-128, 127), "unsigned char": (0, 255), "unsigned long": (0, 2**62)}


def head(v, ty):
    lo, hi = RANGE[ty]
    trips = r.choice([0, 1, 2, 3, 3, 3, 4, 5, 8, 9, 10])
    st = r.choice([1, 1, 1, 2, 3, 7])
    up = r.random() < .7
    if up:
        a = max(lo, r.choice([-1, 0, 0, 1, -3, hi - trips * st - st]))
        e = a + trips * st
        k = r.randint(0, 3)
        if e - 1 < lo:
            k = 0         # 符号なしの <= -1 は終わらない
        c = [f"{v} < {e - (r.randint(0, st - 1) if trips else 0)}", f"{v} <= {e - 1}", f"{e} > {v}", f"{v} != {e}"][k]
        inc = r.choice([f"{v}++", f"++{v}"]) if st == 1 else f"{v} += {st}"
    else:
        a = min(hi, max(lo + (trips + 1) * st, r.choice([1, 2, 5, 9])))
        e = a - trips * st
        k = r.randint(0, 3)
        c = [f"{v} > {e}", f"{v} >= {e + 1}", f"{e} < {v}", f"{v} != {e}"][k]
        inc = r.choice([f"{v}--", f"--{v}"]) if st == 1 else f"{v} -= {st}"
    return a, c, inc


def body(vs, depth, k):
    v = vs[-1]
    ix = " + ".join(f"(unsigned){x} * {r.choice([1, 2, 3, 8, 16])}u" for x in vs)
    s = []
    for _ in range(r.randint(1, 2)):
        s.append(r.choice([
            f"n += p[({ix} + (unsigned)x) & 63];",
            f"if ({' || '.join(vs)}) n += p[({ix} + 64) & 63];",
            f"if ({v} {r.choice(['==', '<', '>'])} {r.choice(['x', '1', '0'])}) n ^= (unsigned long){v} * 5;",
            f"p[({ix}) & 63] = (int)(n & 0xffff) + (int)({v} & 0xff);",
            f"n = n * 3 + (unsigned long){v};",
            f"f += (float)p[({ix}) & 63] * {r.choice(['0.1f', '1.7f'])};",
            f"q[({ix}) & 15] += {v} & 15;",
        ]))
    if r.random() < .3:
        s.insert(r.randint(0, len(s)), f"if ((n & {r.choice([1, 3, 7])}) == {r.randint(0, 3)}) {r.choice(['break', 'continue', 'break', 'continue', 'return n + 5'])};")
    if r.random() < .05:
        s.append(f"if (n == 12345) {v} = {v};")
    if depth < 3 and r.random() < (.6 if depth == 1 else .3):
        s.insert(r.randint(0, len(s)), loop(vs, depth, k))
    return " ".join(s)


def loop(vs, depth, k):
    v = "ijkl"[len(vs)]
    ty = r.choice(["int", "int", "int"] + list(RANGE))
    a, c, inc = head(v, ty)
    b = body(vs + [v], depth + 1, k)
    if r.random() < .3:
        return f"{{ {ty} {v}; for ({v} = {a}; {c}; {inc}) {{ {b} }} n += (long){v}; }}"
    return f"for ({ty} {v} = {a}; {c}; {inc}) {{ {b} }}"


print("#include <stdio.h>\n#include <string.h>")
for k in range(N):
    inner = loop([], 0, k)
    if r.random() < .6:
        inner = f"for (int y = 0; y < m; y++) {{ {inner} x += y; }}"
    print(f"static long f{k}(int *p, short *q, int x, int m, float *fr) {{ unsigned long n = 0; float f = 0; {inner} *fr = f; return n; }}")
print("""int main(void) {
    static long (*const fs[])(int *, short *, int, int, float *) = {""")
print("        " + ", ".join(f"f{k}" for k in range(N)))
print("""    };
    for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++)
        for (int t = 0; t < 5; t++) {
            int p[64]; short q[16]; float f = 0; unsigned h = 0;
            for (int i = 0; i < 64; i++) p[i] = (i * 37 + t * 11) % 23 - 5;
            for (int i = 0; i < 16; i++) q[i] = i;
            long n = fs[k](p, q, t * 3 - 2, t * 2, &f);
            for (int i = 0; i < 64; i++) h = h * 31 + (unsigned)p[i];
            for (int i = 0; i < 16; i++) h = h * 31 + (unsigned)q[i];
            printf("%u %d %ld %a %x\\n", k, t, n, f, h);
        }
    return 0;
}""")
