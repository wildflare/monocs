#!/usr/bin/env python3
# ループを挟んだ読み直し（ir_loadelim.c の ir_avail_loop）と、足したばかりの添字で読む条件（ir_strength.c の
# ir_sr_early_loads。while (a[++i] < p) など）の試験を生成する（2026-12-23。run.sh の 8v）。
#
#   python3 reload_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 100
TY = ["int", "unsigned", "unsigned char", "signed char", "short", "unsigned short", "long", "float", "double"]
IX = ["int", "int", "long", "unsigned", "unsigned short"]
LEN = 64      # 配列の長さ。両端は番兵


def inner(ty, k):
    """中のループ。a[0] は最小、a[LEN - 1] は最大の番兵なので、必ず止まる"""
    st = r.choice(["", "", "", f"b[c & 31] = ({ty})(c & 63);", "g++;", "a[LEN / 2] = a[LEN / 2];", "*q = c & 1023;", "*u = c & 63;",
                   "c += (long)a[3];", "touch(&g);", "if (c & 1) { c += 3; continue; }", "s.x = c & 1023;", "c ^= s.x + g;"])
    up = r.random() < .5
    cond = r.choice(["a[++i] < p", "a[i += 1] < p", "a[i + 1] < p && ++i"]) if up else \
        r.choice(["a[--j] > p", "a[j -= 1] > p", "a[j - 1] > p && j--"])
    v = "i" if up else "j"
    guard = f"{v} < LEN - 1" if up else f"{v} > 0"
    w = r.randint(0, 3)
    if w == 0:
        return f"while ({cond}) {{ c++; {st} }}"
    if w == 1:
        return f"while (a[{v}] {'<' if up else '>'} p && {guard}) {{ {v}{'++' if up else '--'}; c += 5; {st} }}"
    if w == 2:
        return f"for (; a[{v}] {'<' if up else '>'} p; {v}{'++' if up else '--'}) {{ c ^= {v}; {st} }}"
    return f"do {{ {v}{'++' if up else '--'}; c += {v}; {st.replace('continue;', '')} }} while ({guard} && a[{v}] {'<' if up else '>'} p);"


def func(k):
    ty, ix = r.choice(TY), r.choice(IX)
    use = lambda: r.choice(["c += (long)a[i];", "c = c * 3 + (long)a[j];", "c ^= g;", "c += s.x * 7u;", "c += (long)b[c & 31];",
                            "if (i < j) { " + ty + " t = a[i]; a[i] = a[j]; a[j] = t; }", "c += *q;", "c -= *u;", "g = c & 4095;"])
    b = []
    for _ in range(r.randint(2, 4)):
        b += [use() for _ in range(r.randint(1, 3))] + [inner(ty, k)]
    b += [use(), use()]
    body = "\n        ".join(b)
    return f"""static unsigned long f{k}({ty} *a, {ty} *b, int *q, unsigned char *u, {ty} p) {{
    unsigned long c = 1;
    for (int n = 0; n < 3; n++) {{
        {ix} i = n, j = LEN - 1 - n;
        {body}
    }}
    return c;
}}
"""


print(f"""#include <stdio.h>
#include <string.h>
#define LEN {LEN}
static int g;
static struct {{ int y, x; }} s;
__attribute__((noinline)) static void touch(int *p) {{ *p += 3; }}
""")
tys = []
for k in range(N):
    f = func(k)
    print(f)
    tys.append(f.split("(", 1)[1].split(" *a", 1)[0])
print("int main(void) {")
for k, ty in enumerate(tys):
    print(f"""    for (int t = 0; t < 4; t++) {{
        {ty} a[LEN + 2], b[32]; int q = t; unsigned h = 0;
        for (int i = 0; i < LEN + 2; i++) a[i] = ({ty})((i * 37 + t * 11) % 100 + 1);
        for (int i = 0; i < 4; i++) a[i] = 0, a[LEN + 1 - i] = 120;
        for (int i = 0; i < 32; i++) b[i] = ({ty})(i * 3);
        g = t; s.x = t + 1;
        unsigned long c = f{k}(a, t & 1 ? a + 8 : b, t & 2 ? &g : &q, t == 3 ? (unsigned char *)&s.x : (unsigned char *)&q, ({ty})(20 + t * 25));
        for (int i = 0; i < LEN + 2; i++) h = h * 31 + (int)a[i];
        for (int i = 0; i < 32; i++) h = h * 31 + (int)b[i];
        printf("{k} %d %lx %x %d %d %d\\n", t, c, h, q, g, s.x);
    }}""")
print("    return 0;\n}")
