#!/usr/bin/env python3
# 定数で割りながら回るループ（while (v) { s += v % 10; v /= 10; }。ir_loop.c の ir_unroll_div）と、続けて割る計算
# （(y / c1) / c2・(y / c1) % c2。ir_div.c の ir_div_chain）の試験を生成する（2026-12-23。run.sh の 8w）。
#
#   python3 digit_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 100
TY = ["unsigned", "unsigned", "int", "int", "unsigned long", "long", "unsigned short", "short", "unsigned char", "signed char"]
CS = [3, 5, 6, 7, 10, 10, 10, 10, 11, 12, 13, 25, 60, 100, 125, 641, 1000, 10007, 32767]


def loop():
    ty, c = r.choice(TY), r.choice(CS)
    d = c if r.random() < .75 else r.choice(CS + [2, 4, 16])
    dv = r.choice([f"v /= {c};", f"v = v / {c};", f"v = v / {c}u;" if "unsigned" in ty else f"v /= {c};"])
    use = lambda: r.choice([f"s += v % {d};", f"s = s * 31 + v % {d};", "s ^= v;", f"n++, s += v % {d} == 0;", f"b[n++ & 31] = '0' + (v % {d} & 63);",
                            f"if (v % {d} == 1) s += 100;", f"s += v / {d};", f"s += (v / {d}) % {r.choice(CS)};"])
    body = [use() for _ in range(r.randint(1, 3))]
    ex = r.random()
    if ex < .12:
        body.append(f"if (v % {d} == {r.randint(0, 5)}) break;")
    step = r.random() < .2
    if not step:
        body.insert(r.randint(0, len(body)), dv)
        if ex > .9:
            body.append("if (s & 1) continue;")
            body.append("s += 5;")
    elif ex > .8:
        body.insert(1, "if (s & 1) continue;")
    cond = r.choice(["v", "v", "v != 0", "v > 0" if r.random() < .5 else "v", f"v >= {c}", "v && n < 9"])
    text = "\n        ".join(body)
    if step:
        return ty, f"for (; {cond}; {dv[:-1]}) {{\n        {text}\n    }}"
    if r.random() < .3:
        return ty, f"do {{\n        {text}\n    }} while ({cond});"
    return ty, f"while ({cond}) {{\n        {text}\n    }}"


def chain():
    ty = r.choice(TY)
    b = []
    for _ in range(r.randint(1, 4)):
        c = [r.choice(CS + [2, 8, 46341, 1000000]) * r.choice([1, 1, 1, 1, -1] if "unsigned" not in ty else [1]) for _ in range(3)]
        b.append(r.choice([f"s = s * 31 + v / {c[0]} / {c[1]};", f"s = s * 31 + v / {c[0]} % {c[1]};",
                           f"s = s * 31 + v / {c[0]} / {c[1]} % {c[2]};", f"{{ {ty} q = v / {c[0]}; s = s * 31 + q % {c[1]} + q / {c[1]}; }}",
                           f"s = s * 31 + v % {c[0]} / {c[1]};"]))
    return ty, "\n    ".join(b)


print("#include <stdio.h>\nstatic char b[32];")
tys = []
for k in range(N):
    ty, t = loop() if r.random() < .7 else chain()
    tys.append(ty)
    print(f"static unsigned long f{k}({ty} v) {{\n    unsigned long s = 0;\n    int n = 0;\n    {t}\n    return s * 31 + n + (unsigned long)v;\n}}")
print("""int main(void) {
    static const unsigned long xs[] = {0, 1, 2, 9, 10, 11, 99, 100, 101, 999, 1000, 32767, 32768, 65535, 65536, 99999, 100000, 1234567,
        2147483646, 2147483647, 2147483648, 4294967294, 4294967295, 4294967296, 9999999999, 9223372036854775807, 9223372036854775808ul,
        18446744073709551615ul, 18446744073709551606ul, 18446744073709551517ul, 0x9e3779b97f4a7c15};
    unsigned long h, x;""")
for k, ty in enumerate(tys):
    print(f"""    h = {k}; x = {k + 1};
    for (int i = 0; i < 31; i++) h = h * 0x100000001b3 ^ f{k}(({ty})xs[i]);
    for (int i = 0; i < 300; i++) x = x * 6364136223846793005 + 1442695040888963407, h = h * 0x100000001b3 ^ f{k}(({ty})(x >> (i & 63)));
    for (int i = 0; i < 32; i++) h = h * 31 + b[i], b[i] = 0;
    printf("{k} %lx\\n", h);""")
print("    return 0;\n}")
