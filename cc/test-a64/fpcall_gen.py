#!/usr/bin/env python3
# 浮動小数点の引数・戻り値を v0〜v7 のまま使う所（ir_fpfix.c。2026-12-23）と、小さなフレームの入口・出口（ir_emit_fn.c）の試験を作る。
# float・double・整数・HFA の引数と戻り値を持つ関数が、互いに呼び合い、値を呼び出しの前後・ループ・分岐・sqrt・memcpy で使う。
# 計算は小さな整数に収まる値だけなので、丸めの違いは出ない。2 つのファイルに分けて出し、GCC と slimcc を混ぜてつないでも
# 同じ結果になることを確かめる（run.sh の 8l）。使い方: fpcall_gen.py 種 0|1|main > x.c
import random, sys
R = random.Random(int(sys.argv[1])); part = sys.argv[2]
N = 24
T = ['double', 'float', 'int', 'long', 'V2', 'V3']
W = [6, 4, 3, 1, 1, 1]
HEAD = '''#include <math.h>
#include <stdio.h>
#include <string.h>
typedef struct { float x, y; } V2; typedef struct { double x, y, z; } V3; typedef struct { long a[7]; } Big;
extern double G; extern int gi; extern float gf[8];
static inline double C(double v) { return v > 4096 || v < -4096 ? (double)((long)v % 4096) : v; }   // 大きくなりすぎないように
'''
sig = [(R.choices(T, W)[0], [R.choices(T, W)[0] for _ in range(R.choice([0, 1, 1, 2, 2, 3, 4, 7, 11]))]) for _ in range(N)]
def proto(i): return f'{sig[i][0]} f{i}({", ".join(f"{t} a{k}" for k, t in enumerate(sig[i][1])) or "void"})'
def sc(name, t):   # double の値として読む式
    return {'V2': R.choice([f'{name}.x', f'{name}.y']), 'V3': R.choice([f'{name}.x', f'{name}.y', f'{name}.z'])}.get(t, name)
class F:
    def __init__(s, i): s.i = i; s.v = [(f'a{k}', t) for k, t in enumerate(sig[i][1])]; s.n = 0; s.loop = 0; s.calls = 0
    def leaf(s):
        if s.v and R.random() < .75: return f'(double){sc(*R.choice(s.v))}'
        return R.choice(['G', '(double)gi', 'gf[gi & 7]', f'({R.randint(-9, 9)}.0)', f'{R.randint(1, 9)}.5'])
    def e(s, d=0):
        k = R.randint(0, 13)
        if d > 2 or k < 3: return s.leaf()
        if k < 8: return f'({s.e(d + 1)} {R.choice(["+", "-", "+"])} {s.e(d + 1)})'
        if k == 8: return f'C({s.e(d + 1)} * {R.randint(-3, 3)})'
        if k == 9: return f'-({s.leaf()})'
        if k == 10: return f'fabs({s.e(d + 1)})'
        if k == 11: x = s.leaf(); return R.choice([f'sqrt(floor({x}) * floor({x}))', f'({x} > 0 ? floor(sqrt({x})) : 0)'])
        if k == 12: return f'({s.e(d + 1)} < {s.e(d + 1)} ? {s.e(d + 1)} : {s.e(d + 1)})'
        return s.leaf()
    # 呼び出しは大域変数を変えるので、1 つの文に 1 つ、ほかの項は局所変数だけ（評価の順番で答えが変わらないように）
    def ce(s):
        c = s.call(0) if R.random() < .5 else None
        if not c: return s.e()
        a = f'(double){sc(*R.choice(s.v))}' if s.v else '2.0'
        return R.choice([c, f'{c} + {a}', f'{a} - {c}', f'-{c}', f'fabs({c}) + {a}', f'({c} < {a} ? 1.0 : 3.0)'])
    def cast(s, t, x):
        return {'V2': f'(V2){{(float)({x}), 1}}', 'V3': f'(V3){{{x}, 2, 3}}', 'double': f'C({x})', 'float': f'(float)C({x})'}.get(t, f'({t})C({x})')
    def call(s, d=1):
        if s.i == 0 or s.loop > 1 or s.calls >= 3: return None
        s.calls += 1
        j = R.randrange(s.i); t, a = sig[j]
        c = f'f{j}({", ".join(s.cast(u, s.e(max(d, 2))) if not (w := [n for n, x in s.v if x == u]) or R.random() < .3 else R.choice(w) for u in a)})'
        return f'(double){c}' + {'V2': '.y', 'V3': '.z'}.get(t, '') if t not in ('V2', 'V3') else f'{c}' + {'V2': '.y', 'V3': '.z'}[t]
    def st(s, d=0):
        k = R.randint(0, 10); s.n += 1; n = f'v{s.i}_{s.n}'
        if k <= 3 and d == 0:
            t = R.choices(T, W)[0]; x = s.cast(t, s.ce()); s.v.append((n, t)); return f'{t} {n} = {x};'
        num = [(a, t) for a, t in s.v if t in ('double', 'float')]
        if k <= 5 and num:
            a, t = R.choice(num); return f'{a} = {s.cast(t, f"{a} " + R.choice("+-") + f" {s.ce()}")};'
        if k == 6 and d < 2: return f'if ({s.e()} > {s.leaf()}) {{ {s.st(d + 1)} }} else {{ {s.st(d + 1)} }}'
        if k == 7 and d < 2:
            s.loop += 1; b = s.st(d + 1) + ' ' + s.st(d + 1); s.loop -= 1; return f'for (int i{n} = 0; i{n} < {R.randint(1, 5)}; i{n}++) {{ {b} }}'
        if k == 8: return f'gf[{R.randint(0, 7)}] = (float)C({s.e()});'
        if k == 9: return f'{{ Big b, c; for (int i = 0; i < 7; i++) b.a[i] = i + gi; c = b; memcpy(&b, &c, sizeof b - 8); gi = (gi + (int)b.a[{R.randint(0, 6)}]) & 1023; }}'
        if k == 10: return f'if ({s.leaf()} > {R.randint(5, 40)}) return {s.cast(sig[s.i][0], s.ce())};'
        return f'G = C({s.ce()});'
defs = []
for i in range(N):
    f = F(i); body = '\n  '.join(f.st() for _ in range(R.randint(1, 7)))
    defs.append(f'{proto(i)} {{\n  {body}\n  return {f.cast(sig[i][0], f.ce())};\n}}')
print(HEAD); print('\n'.join(proto(i) + ';' for i in range(N)))
if part != 'main':
    print('\n'.join(d for i, d in enumerate(defs) if i % 2 == int(part)))
else:
    print('double G; int gi; float gf[8];\nint main(void) { for (int r = 0; r < 12; r++) { G = r * 3 - 9; gi = r * 5; for (int i = 0; i < 8; i++) gf[i] = i * r;')
    for i, (t, a) in enumerate(sig):
        x = ', '.join({'V2': f'(V2){{r + {k}, {k}}}', 'V3': f'(V3){{r, {k}, -r}}'}.get(u, f'({u})(r * {k + 1} - {R.randint(0, 9)})') for k, u in enumerate(a))
        p = {'V2': 'v.x + v.y', 'V3': 'v.x + v.y + v.z'}.get(t, 'v')
        print(f'  {{ {t} v = f{i}({x}); printf("{i} %.3f %.3f %d\\n", (double)({p}), G, gi); }}')
    print('} double s = 0; for (int i = 0; i < 8; i++) s += gf[i]; printf("%.3f\\n", s); return 0; }')
