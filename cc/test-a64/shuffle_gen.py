#!/usr/bin/env python3
# 1 回ごとに値を入れ替えるループ（gcd・フィボナッチ・前の節点を覚えるなど）で、抜けた先が写す前・後の値を使う形
# （ir_outssa.c の ir_restore_on_exit）と、割り算の余りで決まる分岐（ir_hoist.c の ir_hoist_after_div）の試験を生成する。
# GCC と slimcc の出力が同じことを確かめる（run.sh の 8G）
#   python3 shuffle_gen.py [乱数の種] [関数の数] > t.c
import random
import sys

def fn(r, k):
    fp = r.random() < 0.2
    t = "double" if fp else r.choice(["unsigned", "unsigned long", "int", "unsigned"])
    u = {"int": "unsigned", "double": "double"}.get(t, t)
    n = r.randint(2, 5)
    v = [f"v{i}" for i in range(n)]
    ops = ["+", "-", "*"] if fp else ["+", "-", "*", "^", "|", "&"]
    def e(names):
        a, b = r.choice(names), r.choice(names)
        q = r.random()
        if fp:
            return f"({a} {r.choice('+-')} {b} * 0.5)"
        if q < 0.3:
            return f"({t})(({u}){a} {r.choice('/%')} (({u}){b} | {r.choice([1, 3, 8])}))"
        if q < 0.4:
            return a
        return f"({t})(({u}){a} {r.choice(ops)} ({u}){b})"
    body = [f"{t} t0 = {e(v)};", f"{t} t1 = {e(v + ['t0'])};"]
    names = v + ["t0", "t1"]
    if r.random() < 0.5:
        # n % d == 0 で抜ける・d を進める
        body.append(f"if (({'(unsigned long)(t0 < 0 ? -t0 : t0) % 1000' if fp else f'({u})' + r.choice(names)}) % (q + {r.randint(2, 9)}) == {r.randint(0, 1)}) {r.choice(['break', 'break', f'return (long)({r.choice(names)})', 'goto out'])};")
    dst = r.sample(v, r.randint(1, n))
    if r.random() < 0.7:        # 並べて写す（回す・入れ替える）
        src = [r.choice(names) for _ in dst]
        body += [f"{t} s{i} = {s};" for i, s in enumerate(src)] + [f"{d} = s{i};" for i, d in enumerate(dst)]
    else:
        body += [f"{d} = {r.choice(names)};" for d in dst]
    step = r.choice(["q++", "q += 2", "q = q * 3 + 1"])
    cond = r.choice(["q * q <= lim", "q < lim", f"{v[0]} != {v[-1]}" if not fp else "q < lim", f"{r.choice(v)} > {r.choice(v)}"])
    loop = r.choice(["for (unsigned q = 1, g = 0; (C) && g < 40; S, g++) { B }", "unsigned q = 1, g = 0; do { B S; } while (++g < 40 && (C));",
                     "unsigned q = 1, g = 0; while (C) { B S; if (++g == 40) break; }"]).replace("C", cond).replace("S", step).replace("B", " ".join(body))
    used = r.sample(v, r.randint(1, n))
    ret = " + ".join(f"(unsigned long)(long){x} * {2 * i + 1}" for i, x in enumerate(used)) if not fp else " + ".join(f"(unsigned long)(long)({x} > 1e9 || {x} < -1e9 ? 7 : {x}) * {2 * i + 1}" for i, x in enumerate(used))
    return f"""static unsigned long f{k}({', '.join(f'{t} {x}' for x in v)}, unsigned lim) {{
  {loop}
out:
  return {ret};
}}
static unsigned long t{k}(void) {{
  unsigned long h = 0;
  for (unsigned i = 0; i < 60; i++) h = h * 31 + f{k}({', '.join(f'({t})((i * {r.choice([7919, 13, 104729, 3])}u + {r.randint(0, 50)}) % {r.choice([1000, 77, 65536])})' for _ in v)}, i * i % 500);
  return h;
}}
"""

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
n = int(sys.argv[2]) if len(sys.argv) > 2 else 120
print("#include <stdio.h>")
for k in range(n):
    print(fn(r, k))
print("typedef unsigned long F(void);\nstatic F *fs[] = {" + ", ".join(f"t{k}" for k in range(n)) + "};")
print('int main(void) {\n  for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++) printf("%u %lu\\n", k, fs[k]());\n}')
