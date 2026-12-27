#!/usr/bin/env python3
# 大域変数の読み書き（adrp と :lo12:）、abs、ずらして取り出す形（ubfx・sbfiz）、引いた値での分岐（subs・adds）、上位 32 ビットの
# 決まっていない int の受け渡し（2026-12-27。run.sh の 8B）の乱数の試験。
#   gvar_gen.py 種 a|b   2 つのファイル（a と b は互いの関数と変数を使う。別々のコンパイラで作ってつないでもよい）
import random, sys

seed, part = int(sys.argv[1]), sys.argv[2]
R = random.Random(seed)
INT = ["signed char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long", "unsigned long"]
NV, NF = 24, 60
out = {"a": [], "b": []}
other = {"a": "b", "b": "a"}

vars_ = []
for i in range(NV):
    p, k = R.choice("ab"), R.randrange(6)
    t = R.choice(INT)
    v = R.randrange(-1 << 31, 1 << 31)
    if k < 3:
        d, init, uses = f"{t} v{i}", str(v), [f"v{i}"]
    elif k == 3:
        n = R.randrange(2, 9)
        d, init, uses = f"{t} v{i}[{n}]", "{" + ", ".join(str(R.randrange(-99, 99)) for _ in range(n)) + "}", [f"v{i}[{j}]" for j in range(n)]
    elif k == 4:
        ts = [R.choice(INT) for _ in range(4)]
        d = f"struct S{i} v{i}"
        s = f"struct S{i} {{ " + " ".join(f"{x} m{j};" for j, x in enumerate(ts)) + " };"
        out["a"].append(s), out["b"].append(s)
        init, uses = "{" + ", ".join(str(R.randrange(-99, 99)) for _ in ts) + "}", [f"v{i}.m{j}" for j in range(4)]
    else:
        ft = R.choice(["float", "double"])
        d, init, uses = f"{ft} v{i}", str(R.randrange(-50, 50)) + ".5", [f"v{i}"]
    if R.random() < 0.2:
        d = "_Alignas(16) " + d
    vars_.append((uses, k == 5))
    out[p].append(f"{d} = {init};")
    out[other[p]].append(f"extern {d};")
ints = [u for us, f in vars_ if not f for u in us]
flts = [u for us, f in vars_ if f for u in us]

def lv():
    return R.choice(ints)

def expr(d=0):
    k = R.randrange(13)
    if d > 2 or k < 3:
        return R.choice(["x", "y", "l", lv(), str(R.randrange(-300, 300))])
    if k < 6:
        n = R.randrange(1, 31)
        return f"(({R.choice(['int', 'unsigned', 'long', 'unsigned long'])})({expr(d + 1)}) >> {n} & {(1 << R.randrange(1, 33)) - 1}u)"
    if k == 6:
        return f"((long)({R.choice(INT)})({expr(d + 1)}) * {1 << R.randrange(1, 20)})"
    if k == 7:
        return f"abs((int)({expr(d + 1)}) >> 1)"
    if k == 8:
        return f"labs((long)({expr(d + 1)}) >> 1)"
    return f"({'unsigned long' if k < 11 else 'unsigned'})({expr(d + 1)}) {R.choice('+-^&|')} ({expr(d + 1)})"

def stmt(d=0):
    k = R.randrange(10)
    small = f"(int)(({expr(1)}) & 0xfffff)"
    if k == 0:
        t = R.choice(["int", "unsigned", "long", "unsigned long", "unsigned char", "short"])
        loop = R.choice([("while (n--)", ""), ("do", " while (n--);")])
        return f"{{ {t} n = {R.randrange(0, 12)}; {loop[0]} {{ s = s * 3 + n; {stmt(1) if d == 0 else ''} }}{loop[1]} }}"
    if k == 1:
        return f"{{ int c = {small} - {small}; if (c {R.choice(['<', '<=', '>', '>=', '==', '!='])} 0) s += c; else s ^= c * 5L; }}"
    if k == 2:
        c = R.randrange(1, 5000)
        return f"{{ int c = {small} {R.choice('+-')} {c}; if (c {R.choice(['<', '<=', '>', '>=', '==', '!='])} 0) {lv()} += (unsigned long)c; s += c; }}"
    if k == 7:      # 上位 32 ビットに別の値の入った long から取り出した int の計算
        return (f"{{ long q = (long)({small}) | (long)y << 32; int c = (int)q; s {R.choice(['+=', '^='])} c * {R.randrange(2, 99)}; "
                f"s += (long)(c - {R.randrange(1, 9)}) * 3; {lv()} = c + 1; }}")
    if k == 3 and flts:
        f = R.choice(flts)
        return f"{f} = {f} * 0.5f + (short)({expr(1)}); s += (long){f};"
    if k < 7:
        return f"{lv()} {R.choice([chr(61), chr(43) + chr(61), chr(94) + chr(61)])} (unsigned long)({expr()});"
    return f"s += {expr()};"

for i in range(NF):
    p = R.choice("ab")
    t = R.choice(["int", "unsigned", "long", "short", "unsigned char", "_Bool"])
    sig = f"{t} f{i}(int x, unsigned y, long l)"
    out[other[p]].insert(0, f"{sig};")
    body = []
    for _ in range(R.randrange(1, 6)):
        body.append(stmt())
    if i and R.random() < 0.6:          # 上位に中身の残った long を int に切り詰めて渡す・返す
        body.append(f"s += f{R.randrange(i)}((int)(l * 0x100000001L + s), (unsigned)(s >> 3), s);")
    out[p].append(f"__attribute__((noinline)) {sig} {{ long s = l; {' '.join(body)} return ({t}){R.choice(['s', '(s >> 7)', '(s + x)'])}; }}")

main = ["int main(void) {", "  long h = 0;", "  for (int r = 0; r < 4; r++) {"]
for i in range(NF):
    main.append(f"    h = h * 31 + (long)f{i}((int)(h * 77 + r), (unsigned)h, h >> 9); printf(\"%lx\\n\", h);")
main += ["  }"] + [f"  printf(\"%ld\\n\", (long){u});" for u in ints + flts] + ["  return 0;", "}"]
if part == "a":
    out["a"] += main
print("#include <stdio.h>\n#include <stdlib.h>")
decls = [x for x in out[part] if x.startswith("struct S")]
protos = [x for x in out[part] if x.endswith("l);")]
print("\n".join(decls + protos + [x for x in out[part] if x not in decls and x not in protos]))
