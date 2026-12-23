#!/usr/bin/env python3
# 条件がメモリを読むループの反転（ir_rotate.c）、入れ子の if を ccmp と 1 つの csel に（ir_ifcvt.c の ir_ifcvt_nested1）、
# csinc・csinv・csneg（ir_fuse.c の ir_fold_select）の試験を生成する（2026-12-23）。
# 文字列・配列を端の印までたどるループを、いろいろな型・進み方・終わりの条件・本体（書き換え・continue・break・
# 入れ子の if・値を選ぶ形・!x）で作り、GCC と slimcc の出力を比べる（run.sh の 8r）。
#
#   python3 scan_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 120
ETY = ["char", "signed char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long"]
VTY = ["int", "unsigned", "long", "unsigned long", "short", "unsigned char"]
OPS = ["<", "<=", ">", ">=", "==", "!="]


def cond(names):
    a = r.choice(names)
    k = r.randint(0, 5)
    if k == 0:
        return f"!{a}"
    if k == 1:
        return a
    if k == 2:
        return f"({a} == {r.randint(0, 9)} || {r.choice(names)} == {r.randint(0, 40)})"
    if k == 3:
        return f"({a} & {r.choice([1, 2, 4, 7])})"
    return f"{a} {r.choice(OPS)} {r.choice(names + [str(r.randint(-3, 60))])}"


def update(v):
    o = r.choice(["n", "m", "in"])
    return r.choice([
        f"{v}++;", f"{v} += 1;", f"{v} = -{o};", f"{v} = ~{v};", f"{v} = {o} + 1;", f"{v} = {o};",
        f"{v} = {r.randint(-5, 5)};", f"{v} = -{v};", f"{v} += {r.randint(2, 9)};",
    ])


def stmt():
    names = ["c", "n", "m", "in"]
    k = r.randint(0, 8)
    v = r.choice(["n", "m"])
    if k <= 1:
        return f"if ({cond(names)}) {update(v)}"
    if k == 2:
        return f"if ({cond(names)}) if ({cond(names)}) {update(v)}"
    if k == 3:
        return f"if ({cond(names)} && {cond(names)}) {update(v)}"
    if k == 4:
        return f"if ({cond(names)}) {{ if ({cond(names)}) {update(v)} }} else {update(v)}"
    if k == 5:
        o = r.choice(["n", "m"])
        return f"{v} = {cond(names)} ? {r.choice([v, o, 'in'])} : {r.choice([o + ' + 1', '-' + o, '~' + o, 'in + 1'])};"
    if k == 6:
        return f"{{ int sp = c == {r.randint(0, 40)} || c == {r.randint(0, 40)}; if (!sp && !in) n++; in = !sp; }}"
    if k == 7:
        return f"if ({cond(names)}) in = !in;"
    return f"in = !({cond(names)});"


def func(k):
    ty, vt, wt = r.choice(ETY), r.choice(VTY), r.choice(VTY)
    form = r.randint(0, 5)
    lim = r.randint(1, 60)
    body = [stmt() for _ in range(r.randint(1, 3))]
    if r.random() < .35:
        body.insert(r.randint(0, len(body)), r.choice([
            f"if (c > {lim}) *p = c - {r.randint(1, 9)};", f"p[1] ^= {r.randint(1, 3)} * (p[1] != 0 && p[1] > 8);",
            f"if ({cond(['c', 'n'])}) *p ^= 1;"]).replace("*p", "AT").replace("p[1]", "NX"))
    if r.random() < .25:
        body.insert(r.randint(0, len(body)), f"if (c == {r.randint(0, 60)}) {r.choice(['break', 'BUMP continue'])};"
                    .replace("BUMP continue;", "{ BUMP continue; }"))
    text = "\n        ".join(body)
    head = f"static long f{k}({ty} *p, int len, long lim) {{\n    {vt} n = 0; {wt} m = {r.randint(0, 5)}; int in = 0; {ty} *p0 = p;\n"
    step = r.choice([1, 1, 1, 2, 3])
    if form <= 1:       # while (*p)
        at, nx, bump = "*p", "p[1]", f"p += {step};"
        text = text.replace("NX", nx if step == 1 else at)
        loop = f"    for (; *p; p += {step}) {{\n        {ty} c = *p;\n        {text}\n    }}\n"
        if form == 1:
            loop = f"    while (*p) {{\n        {ty} c = *p;\n        {text}\n        {bump}\n    }}\n"
        end = "p - p0"
        if form == 0:
            bump = ""
    elif form == 2:     # while (a[i] op x) i++（印は 0）
        it = r.choice(["int", "long", "unsigned", "unsigned char"])
        at, nx, bump = "p[i]", "p[i]", "i++;"
        loop = f"    {it} i = 0;\n    while (p[i] != 0) {{\n        {ty} c = p[i];\n        {text}\n        i++;\n    }}\n"
        end = "i"
    elif form == 3:     # 後ろから
        at, nx, bump = "*p", "*p", "p--;"
        loop = f"    p += len - 1;\n    while (*p > 0) {{\n        {ty} c = *p;\n        {text}\n        p--;\n    }}\n"
        end = "p - p0"
    elif form == 4:     # 値と回数の両方
        at, nx, bump = "*p", "*p", "p++;"
        loop = f"    while (*p != 0 && p - p0 < lim) {{\n        {ty} c = *p;\n        {text}\n        p++;\n    }}\n"
        end = "p - p0"
    else:               # qsort の形（本体が小さいループ 2 つ）
        at, nx, bump = "p[i]", "p[i]", "i++;"
        loop = (f"    int i = 0, j = len - 1;\n    {ty} c = p[len / 2];\n    while (p[i] < c) i++;\n"
                f"    while (p[j] > c) j--;\n    n = i; m = j;\n    for (; p[i]; i++) {{\n        c = p[i];\n        {text}\n    }}\n")
        end = "i * 100 + j"
        bump = ""
    loop = loop.replace("AT", at).replace("NX", nx).replace("BUMP", bump)
    return head + loop + f"    return (long)n * 31 + (long)m * 7 + in * 3 + ({end});\n}}\n"


print("#include <stdio.h>\n#include <string.h>")
used = []
for k in range(N):
    s = func(k)
    print(s)
    ty = s.split("(", 2)[1].rsplit("*p, int", 1)[0].strip()
    used.append((k, ty))
print("""static unsigned seed = 12345;
static int rnd(int n) { seed = seed * 1103515245 + 12345; return (int)(seed >> 16) % n; }
static unsigned long sum(const void *p, int n) {
    const unsigned char *b = p; unsigned long h = 5381;
    for (int i = 0; i < n; i++) h = h * 33 + b[i];
    return h;
}""")
for t in ETY:
    n = t.replace(" ", "_")
    print(f"""static void go_{n}(int k, long (*f)({t} *, int, long)) {{
    static const int lens[] = {{1, 2, 3, 7, 40, 200}};
    for (int t = 0; t < 12; t++) {{
        {t} raw[216]; int len = lens[t % 6];
        memset(raw, 0, sizeof raw);
        {t} *a = raw + 4;
        for (int i = 0; i < len; i++) a[i] = ({t})(1 + rnd(t < 6 ? 50 : 120));
        long v = f(a, len, rnd(60));
        printf("%d %d %ld %lx\\n", k, t, v, sum(raw, sizeof raw));
    }}
}}""")
print("int main(void) {")
for k, ty in used:
    print(f"    go_{ty.replace(' ', '_')}({k}, f{k});")
print("    return 0;\n}")
