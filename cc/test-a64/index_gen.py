#!/usr/bin/env python3
# int の添字の計算（ldr [a, w, sxtw]。ir_index_sxtw）・上位 32 ビットを捨ててよい計算（ir_mark_low32）・*p++ の並べ方（ir_sink_steps）・
# 入れ子のループで逃がす値（ir_spill_weights）の、乱数の関数。GCC と同じ出力になること（2026-12-28）
import random
import sys
R = random.Random(int(sys.argv[1]))
N = int(sys.argv[2]) if len(sys.argv) > 2 else 60
T = [("signed char", "sc"), ("unsigned char", "uc"), ("short", "sh"), ("unsigned short", "us"), ("int", "si"), ("unsigned", "ui"), ("long", "sl"), ("float", "fl"), ("double", "db")]
print("#include <stdio.h>\n#include <string.h>\n#define NI __attribute__((noinline))")
for t, n in T:
    print(f"static {t} {n}[1024];")
print("int gi; unsigned gu; long gl; static unsigned long h;\nstatic void mix(const void *p, int n) { const unsigned char *b = p; for (int i = 0; i < n; i++) h = h * 1099511628211UL + b[i]; }")
def leaf(vs):
    return R.choice(vs + ["gi", str(R.randrange(-9, 200)), "(int)gu", "(int)gl"])
# 値が小さく収まる int の式（あふれない）
def e(vs, d):
    if d == 0:
        return leaf(vs)
    a, b = e(vs, d - 1), e(vs, d - 1)
    return R.choice([f"(({a}) % 1000 + ({b}) % 1000)", f"(({a}) % 1000 - ({b}) % 1000)", f"(({a}) >> {R.randrange(1, 20)})", f"(({a}) % 300 * {R.randrange(2, 90)})",
                     f"(int)((unsigned)({a}) >> {R.randrange(1, 12)} | (({b}) & {R.choice([0xffff0000, 0xff, 0x7f00])}U))", f"(({a}) & {R.choice([63, 255, 1023, 4095])})", f"(({a}) ^ ({b}))", f"(int)(({a}) + (long)({b}) * 3)"])
def idx(vs, d=2):
    # 負にもなる添字: 真ん中を指すポインタから
    x = e(vs, d)
    return R.choice([f"({x}) % 256", f"(short)({x}) >> 7", f"(({x}) & 511) - 256", f"(int)((unsigned)({x}) % 500) - 250"])
for f in range(N):
    t = R.sample(range(len(T)), 3)
    a, b, c = (T[k] for k in t)
    cast = lambda ty, x: f"({ty})(({x}) % 100)" if ty not in ("float", "double") else f"({ty})({x})"
    asint = lambda ty, x: f"(int)({x})"
    body = []
    vs = ["x", "y", "i", "s"]
    for _ in range(R.randrange(2, 6)):
        k = R.randrange(7)
        if k == 0: body.append(f"s = (s + {asint(a[0], 'p[' + idx(vs) + ']')}) % 10007;")
        elif k == 1: body.append(f"q[{idx(vs)}] = {cast(b[0], e(vs, 1))};")
        elif k == 2: body.append(f"{{ int k = {idx(vs)}; s = (s + {asint(b[0], 'q[k]')}) % 9973; q[k] = {cast(b[0], 's + k')}; x = k; }}")
        elif k == 3: body.append(f"*w++ = {cast(c[0], 's + (int)p[' + idx(vs) + ']' if a[0] not in ('float', 'double') else 's')}; if (w == we) w = w0;")
        elif k == 4: body.append(f"y = {e(vs, 2)} % 5000;")
        elif k == 5: body.append(f"{{ unsigned u = (unsigned){e(vs, 1)} >> 3; u |= {e(vs, 1)} & 0xffff0000; memcpy(&u, &u, 4); s = (int)((s ^ u) % 8191); }}")
        else: body.append(f"for (int j = 0, d = {R.randrange(1, 9)}; j < {R.randrange(2, 9)}; j++) {{ s = (s + {asint(a[0], 'p[(x + j * d) % 200]')} + {R.choice(['gi', 'y', 'n'])}) % 7919; x = (x + d) % 3000; }}")
    print(f"static NI int f{f}({a[0]} *p, {b[0]} *q, {c[0]} *w, int x, int y, int n) {{ int s = 0; {c[0]} *w0 = w, *we = w + 200; for (int i = 0; i < n; i++) {{ {' '.join(body)} }} return s + (int)(w - w0); }}")
    f_ = (a[1], b[1], c[1])
    if f == 0: calls = []
    calls.append(f"  {{ int r = 0; for (int k = 0; k < 6; k++) {{ gi = k * 77 - 200; gu = k * 0x10203045u; gl = k * 0x123456789L - 5; r = r * 31u + (unsigned)f{f}({f_[0]} + 512, {f_[1]} + 512, {f_[2]} + 512, k * 40 - 90, 1000 - k * 333, k * 5); }} h = h * 31 + r; " + " ".join(f"mix({x}, sizeof {x});" for x in sorted(set(f_[1:]))) + f' printf("{f} %lx\\n", h); }}')
print("int main(void) {\n  for (int i = 0; i < 1024; i++) { sc[i] = i * 7; uc[i] = i * 13; sh[i] = i * 77 - 9000; us[i] = i * 61; si[i] = i * 9973 - 777777; ui[i] = i * 99991u; sl[i] = i * 123457L - 9999999; fl[i] = i * 0.5f - 200; db[i] = 300 - i * 0.25; }")
print("\n".join(calls))
print("}")
