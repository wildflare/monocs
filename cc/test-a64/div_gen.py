#!/usr/bin/env python3
# 定数での割り算・余り（ir_div.c）、ror（ir_match_ror）、madd・msub（ir_fold_madd）の試験を作る（2026-12-22）。
# 割る数を volatile から読んだ本物の割り算と比べ、違えば表示する。使い方: div_gen.py 種 > t.c
import random, sys
R = random.Random(int(sys.argv[1]))
T = {'i32': (32, 1), 'u32': (32, 0), 'i64': (64, 1), 'u64': (64, 0), 'i16': (16, 1), 'u16': (16, 0), 'i8': (8, 1), 'u8': (8, 0)}
def lit(v, t):
    b, s = T[t]
    if s and v == -(1 << (b - 1)) and b >= 32: return f'({t})({v + 1}{"LL" if b == 64 else ""} - 1)'
    return f'({t}){v}' + ('ULL' if not s and b == 64 else 'LL' if b == 64 else 'U' if not s else '')
def consts(t, n):
    b, s = T[t]; hi = (1 << (b - s)) - 1
    c = {1, 2, 3, 5, 6, 7, 10, 12, 14, 25, 28, 100, hi, hi - 1, hi // 2, hi // 2 + 1, hi // 2 + 2, hi // 3}
    while len(c) < n: c.add(R.choice([R.randint(1, hi), R.randint(1, 1 << R.randint(1, b - s)), 1 << R.randint(0, b - s - 1), (1 << R.randint(1, b - s)) + R.choice([-1, 1])]))
    c = [x for x in c if 1 <= x <= hi]
    if s: c += [-x for x in R.sample(c, len(c) // 2)] + [-hi - 1]
    return c
print('''#include <stdint.h>
#include <stdio.h>
typedef int8_t i8; typedef uint8_t u8; typedef int16_t i16; typedef uint16_t u16;
typedef int32_t i32; typedef uint32_t u32; typedef int64_t i64; typedef uint64_t u64;
static int bad; static u64 seed = 88172645463325252ULL, sum;
static u64 rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed >> (seed & 63) ^ (seed >> 20 & 1 ? ~0ULL : 0); }
#define N(t, c, k) (t)(k < 8 ? (u64)(c) * (u64)(k - 4) + (u64)(k & 1) - 1 : k < 12 ? (u64)k - 10 : k < 16 ? ((u64)1 << (sizeof(t) * 8 - 1)) + (u64)k - 14 : k < 24 ? rnd() / (u64)(c) * (u64)(c) - (u64)(k & 1) : rnd())
#define CK(what, t, n, got, want) do { t g_ = (got), w_ = (want); sum = sum * 31 + (u64)g_; if (g_ != w_ && bad++ < 20) printf("%s %s n=%lld got %lld want %lld\\n", what, #t, (long long)(n), (long long)g_, (long long)w_); } while (0)''')
calls = []
for t in T:
    for i, c in enumerate(consts(t, 30 if T[t][0] >= 32 else 16)):
        f = f'{t}_{i}'; L = lit(c, t); b, s = T[t]
        ov = f'if ({L} == -1 && n == (t)((u64)1 << {b - 1})) continue;' if s and c == -1 else ''
        # 余りだけ・商だけ・両方・0 との比べ・正とわかる値・狭い値・ループ
        print(f'''__attribute__((noinline)) static {t} q{f}({t} n) {{ return n / {L}; }}
__attribute__((noinline)) static {t} r{f}({t} n) {{ return n % {L}; }}
__attribute__((noinline)) static int z{f}({t} n) {{ return (n % {L} == 0) + (n % {L} ? 2 : 4) + ((_Bool)(n % {L})) * 8; }}
static void c{f}(void) {{ typedef {t} t; volatile t d = {L};
  for (int k = 0; k < 120; k++) {{ t n = N(t, {L}, k); {ov}
    t q = n / d, r = n % d; CK("/ {c}", t, n, q{f}(n), q); CK("% {c}", t, n, r{f}(n), r); CK("%0 {c}", t, n, z{f}(n), r ? 10 : 5);
    CK("/% {c}", t, n, (t)((u64)(n / {L}) * 3 + (u64)(n % {L})), (t)((u64)q * 3 + (u64)r));
    {{ t m = (t)((u64)n >> {R.choice([1, 2, 5]) + 64 - b}); CK("+/ {c}", t, m, (t)(m / {L}), (t)(m / d)); CK("+% {c}", t, m, (t)(m % {L}), (t)(m % d)); }}
    {{ t m = (t)((u8)n); CK("b/ {c}", t, m, (t)(m / {L}), (t)(m / d)); CK("b% {c}", t, m, (t)(m % {L}), (t)(m % d)); }} }} }}''')
        calls.append(f'c{f}')
rot = []
for w, t in ((32, 'u32'), (64, 'u64')):
    for i in range(8):
        n = R.randint(1, w - 1); m = R.randint(1, w - 1); f = f'{t}_{i}'; o = R.choice('|^+'); o2 = R.choice('&|^')
        print(f'''__attribute__((noinline)) static {t} rot{f}({t} x, {t} y, int i) {{ return (((x >> {n}) {o} (x << {w - n})) {o2} y) ^ ((y << {m}) {o} (y >> {w - m})) + ({t})i; }}
__attribute__((noinline)) static {t} ror{f}({t} x, {t} y, int i) {{ volatile int n = {n}, m = {w - m}; {t} a = x >> n | x << ({w} - n), b = y >> m | y << ({w} - m); return (a {o2} y) ^ b + ({t})i; }}''')
        rot.append(f)
for t in ('i32', 'u32', 'i64', 'u64'):
    k = R.randint(100, 9999)
    print(f'''__attribute__((noinline)) static {t} ma{t}({t} a, {t} b, {t} c, int *p) {{ {t} x = a * b + c, y = c - a * b, z = a * {k} + b, w = (a * b) - c; *p += (int)(x ^ y); return x * 7 + (y ^ z) - (w + (i16)a * (i8)b); }}
__attribute__((noinline)) static {t} mb{t}({t} a, {t} b, {t} c, int *p) {{ volatile {t} v = a * b, u = a * {k}, s = (i16)a * (i8)b; {t} x = v + c, y = c - v, z = u + b, w = v - c; *p += (int)(x ^ y); return x * 7 + (y ^ z) - (w + s); }}''')
print('__attribute__((noinline)) static u64 mix(u32 a, u32 b, u64 c, int d, int e, i64 f) { return (u64)(a * b) + c + (u64)(f + d * e) + (u64)(c - (u64)a * b); }')
print('__attribute__((noinline)) static u64 mix2(u32 a, u32 b, u64 c, int d, int e, i64 f) { volatile u32 p = a * b; volatile int q = d * e; volatile u64 r = (u64)a * b; return p + c + (u64)(f + q) + (c - r); }')
print('int main(void) {')
for c in calls: print(f'  {c}();')
print('  for (int i = 0; i < 2000; i++) { u64 x = rnd(), y = rnd(), z = rnd(); int p = 0, q = 0;')
for f in rot: print(f'    CK("{f}", u64, x, rot{f}(x, y, i), ror{f}(x, y, i));')
for t in ('i32', 'u32', 'i64', 'u64'):
    m = '% 301' if t[0] == 'i' else ''      # 符号つきはあふれさせない
    print(f'    CK("madd", {t}, x, ma{t}(({t})((i64)x {m}), ({t})((i64)y {m}), ({t})((i64)z {m}), &p), mb{t}(({t})((i64)x {m}), ({t})((i64)y {m}), ({t})((i64)z {m}), &q)); CK("p", {t}, x, p, q);')
print('    CK("mix", u64, x, mix(x, y, z, (int)((i64)x % 30000), (int)((i64)y % 30000), z), mix2(x, y, z, (int)((i64)x % 30000), (int)((i64)y % 30000), z)); }')
print('  printf("bad %d sum %016llx\\n", bad, (unsigned long long)sum); return bad != 0; }')
