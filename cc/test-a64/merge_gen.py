#!/usr/bin/env python3
# 分岐の合流の変形（ほかからも来る空の腕の if 変換、合流の読み出しを前へ: ir_if_convert・ir_load_pre。2026-12-22）の試験を作る。
# 配列の要素を比べて添字を選び、選んだ要素を読む・書く文を、&&・|| の if、continue・break、書き込み・呼び出しと
# 混ぜたループを作る。GCC と slimcc の出力が同じことを確かめる（run.sh の 8k）。使い方: merge_gen.py 種 > t.c
import random, sys
R = random.Random(int(sys.argv[1]))
print('''#include <stdio.h>
#include <string.h>
typedef unsigned u; typedef struct { int pri, id; } P; typedef struct { double d; float f; short s; unsigned char c; } Q;
static int h[64]; static u g[64]; static P p[64]; static Q q[64]; static unsigned char b[64]; static long l[64]; static int n;
__attribute__((noinline)) static void touch(int i) { h[i & 63] ^= 1; p[i & 63].pri += 2; }
''')
V = ['x', 'y', 'z', 'm']
def idx(e): return f'({e}) & 63'
def ld(e, k=None):
    k = k if k is not None else R.randint(0, 9)
    return [f'h[{idx(e)}]', f'(int)g[{idx(e)}]', f'p[{idx(e)}].pri', f'p[{idx(e)}].id', f'(int)q[{idx(e)}].d', f'(int)q[{idx(e)}].f',
            f'q[{idx(e)}].s', f'q[{idx(e)}].c', f'b[{idx(e)}]', f'(int)l[{idx(e)}]'][k]
def st(e, v):
    return R.choice([f'h[{idx(e)}] = {v};', f'g[{idx(e)}] = {v};', f'p[{idx(e)}].pri = {v};', f'p[{idx(e)}] = p[{idx(v)}];', f'q[{idx(e)}].d = ({v}) % 1000;',
                     f'q[{idx(e)}].s = {v};', f'b[{idx(e)}] = {v};', f'l[{idx(e)}] = {v};', f'q[{idx(e)}].f = ({v}) % 512;'])
def ex():
    v = R.choice(V)
    return R.choice([v, f'{v} + {R.randint(1, 3)}', f'{v} * 2 + 1', f'{v} - 1', str(R.randint(0, 63)), f'(int)((u){v} >> 1)', 'i'])
def wrap(e): return f'(int)((u)({e}) & 0xffff)'
def cond():
    k = R.randint(0, 3)
    if k == 0:
        j = R.randint(0, 9); return f'{ld(ex(), j)} {R.choice(["<", ">", "<=", "!="])} {ld(ex(), j)}'
    if k == 1: return f'{R.choice(V)} {R.choice(["<", ">=", "==", "!="])} {R.choice(V + ["n", "20"])}'
    if k == 2: return f'{ld(ex())} & {R.choice([1, 2, 4])}'
    return f'{R.choice(V)} & 1'
def conds():
    c = [cond() for _ in range(R.randint(1, 3))]
    return R.choice([' && ', ' || ']).join(f'({x})' for x in c)
def stmt(d=0):
    k = R.randint(0, 13); a, c, m = R.sample(V, 3)
    if k <= 2:      # 添字を選んで、選んだ要素を読む
        j = R.randint(0, 9); mid = R.choice(['', '', st(ex(), 's'), 'touch(z);'])
        return (f'{{ int t = {ex()}, w = {ex()}; ' + (f'{m} = {ld("t", j)} {R.choice(["<", ">="])} {ld("w", j)} ? t : w;' if k else
                f'{m} = t; if (({cond()}) && {ld("w", j)} < {ld("t", j)}) {m} = w;') + f' {mid} s = s * 31 + (u){ld(m, j if R.random() < .8 else None)}; {m} = {wrap(m)}; }}')
    if k >= 12:     # 選ぶ腕の中で、読んだ場所（か、そうかもしれない場所）に書く
        j = R.randint(0, 9)
        lv = ['h[%s]', 'g[%s]', 'p[%s].pri', 'p[%s].id', 'q[%s].d', 'q[%s].f', 'q[%s].s', 'q[%s].c', 'b[%s]', 'l[%s]']
        def w(e): return lv[j if R.random() < .8 else R.randint(0, 9)] % idx(e) + f' = {R.randint(0, 99)};'
        A = [w('t'), w('w'), w('z'), '', 'touch(t);']
        return (f'{{ int t = {ex()}, w = {ex()}; if ({ld("t", j)} {R.choice(["<", ">="])} {ld("w", j)}) {{ {m} = t; {R.choice(A)} }} else {{ {m} = w; {R.choice(A)} }} '
                f's = s * 31 + (u){ld(m, j)}; {m} = {wrap(m)}; }}')
    if k <= 5: return f'if ({conds()}) {a} = {wrap(ex())};'
    if k == 6: return f'if ({conds()}) {{ {a} = {wrap(ex())}; {c} = {wrap(ex())}; }}'
    if k == 7: return f'if ({conds()}) {a} = {wrap(ex())}; else if ({conds()}) {a} = {wrap(ex())}; else {c} = {wrap(ex())};'
    if k == 8: return f'if ({conds()}) {R.choice(["continue", "break"])};'
    if k == 9: return st(ex(), R.choice(['s & 0xff', a]))
    if k == 10 and d < 2: return f'if ({conds()}) {{ {stmt(d + 1)} {stmt(d + 1)} }} else {{ {stmt(d + 1)} }}'
    return f's = s * 7 + (u){ld(ex())} + ({conds()} ? {a} : {c});'
N = 60
for f in range(N):
    body = '\n    '.join(stmt() for _ in range(R.randint(2, 7)))
    print(f'__attribute__((noinline)) static u f{f}(int x, int y, int z, int m) {{ u s = 1; for (int i = 0; i < {R.randint(5, 40)}; i++) {{\n    {body}\n    s += x + y * 3 + z * 5 + m * 7; }} return s; }}')
print('int main(void) { u seed = 12345;\n  for (int r = 0; r < 6; r++) {\n    for (int i = 0; i < 64; i++) { seed = seed * 1103515245 + 12345; int v = seed >> 16 & 0xff; h[i] = v; g[i] = v ^ 5; p[i] = (P){v * 3 & 127, i}; q[i] = (Q){v, v / 2, v - 99, v}; b[i] = v * 7; l[i] = v * 9; } n = seed >> 20 & 31;')
for f in range(N): print(f'    printf("{f} %08x\\n", f{f}(seed >> 3 & 63, seed >> 9 & 63, seed >> 15 & 63, {f}));')
print('    u t = 0; for (int i = 0; i < 64; i++) t = t * 33 + h[i] + g[i] + p[i].pri + p[i].id + (u)q[i].s + (u)(int)q[i].d + b[i] + (u)l[i]; printf("t %08x\\n", t); } return 0; }')
