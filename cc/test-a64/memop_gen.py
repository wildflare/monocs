#!/usr/bin/env python3
# 小さな memcpy・memset・memcmp と型の読み替えの乱数のプログラムを作る（ir_libc.c・ir_mem2reg.c）。memop_gen.py SEED N
import random, sys
R = random.Random(int(sys.argv[1])); N = int(sys.argv[2])
T = {'c': ('uint8_t', 1), 's': ('int16_t', 2), 'i': ('int32_t', 4), 'u': ('uint32_t', 4), 'l': ('uint64_t', 8), 'f': ('float', 4), 'd': ('double', 8)}
print('''#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef union { uint8_t c[8]; int16_t s[4]; int32_t i[2]; uint32_t u[2]; uint64_t l[1]; float f[2]; double d[1]; } U;
static unsigned char in[256], ext[256];
static uint64_t bits_f(float f) { union { float f; uint32_t u; } v = {.f = f}; return f != f ? 7 : v.u; }
static uint64_t bits_d(double d) { union { double d; uint64_t u; } v = {.d = d}; return d != d ? 7 : v.u; }
''')
def val(k, vs):      # 型 k の値になる式
    o = R.choice(vs); e = f'v{o[0]}'
    if o[1] in 'fd' and k not in 'fd': e = f'(uint32_t)(bits_{o[1]}({e}) & 0x7fff)'
    elif o[1] not in 'fd' and k in 'fd': e = f'({T[k][0]})(int16_t){e}'
    elif o[1] not in 'fd': e = f'(uint64_t){e}'          # 符号つきのあふれは未定義動作
    return f'({T[k][0]})({e} {R.choice("+-*")} {R.randint(1, 9)})'
for n in range(N):
    print(f'__attribute__((noinline)) static uint64_t f{n}(int k, const unsigned char *p, unsigned char *q) {{\n  uint64_t h = k;')
    vs = []
    for i in range(R.randint(2, 4)):
        t = R.choice('cisulfd'); vs.append((i, t)); print(f'  {T[t][0]} v{i} = k + {R.randint(0, 99)};')
    for i in range(2): print(f'  U w{i} = {{.l = {{k * {R.randint(3, 99999)}ull}}}};')
    print('  uint8_t a[24]; memset(a, %d, sizeof a);' % R.choice([0, 0, 85, 255]))
    depth = 0
    for _ in range(R.randint(6, 18)):
        c = R.random(); i, t = R.choice(vs); ty, sz = T[t]; w = R.randint(0, 1)
        if c < .12 and depth < 2: print(R.choice(['  if (k & %d) {' % R.randint(1, 7), '  for (int z%d = 0; z%d < (k & 3); z%d++) {' % (depth, depth, depth)])); depth += 1
        elif c < .2 and depth: print('  }'); depth -= 1
        elif c < .3: print(f'  memcpy(&v{i}, p + {R.randint(0, 40)}, {sz});')
        elif c < .38: print(f'  memcpy(q + {R.randint(0, 40)}, &v{i}, {sz});')
        elif c < .48:
            m = R.choice([1, 2, 4, 8]); x, y = (R.randint(0, 8 // m - 1) * m for _ in '12'); print(f'  memcpy((char *)&w{w} + {x}, (char *)&w{1 - w} + {y}, {m});')
        elif c < .58:
            o = R.choice(vs); m = min(sz, T[o[1]][1])
            if o[0] != i and not {t, o[1]} & set('fd'): print(f'  memmove(&v{i}, &v{o[0]}, {R.choice([m, m, max(1, m // 2)])});')
            else: print(f'  memcpy(&w{w}, &v{i}, {sz});')
        elif c < .68: print(f'  w{w}.{t}[{R.randint(0, 8 // sz - 1)}] = {val(t, vs)};')
        elif c < .74: print(f'  v{i} = {val(t, vs)};')
        elif c < .8 and t not in 'fd': print(f'  v{i} = w{w}.{t}[{R.randint(0, 8 // sz - 1)}];')
        elif c < .86: m = R.randint(1, 16); print(f'  memcpy(a + {R.randint(0, 24 - m)}, {R.choice(["p", "q"])} + {R.randint(0, 20)}, {m});')
        elif c < .92:
            m = R.randint(1, 16); same = R.choice(['== 0', '!= 0', ''])
            print(f'  if (memcmp(a + {R.randint(0, 24 - m)}, {R.choice(["p", "q", "a"])}, {m}) {same}) h = h * 5 + 1;')
        else: print(f'  memmove(a + {R.randint(0, 8)}, a + {R.randint(0, 8)}, {R.randint(1, 16)});')
    print('  }' * depth)
    for i, t in vs: print(f'  h = h * 31 + ' + (f'bits_{t}(v{i})' if t in 'fd' else f'(uint64_t)v{i}') + ';')
    print('  for (int i = 0; i < 24; i++) h = h * 31 + a[i];\n  return h * 31 + w0.l[0] * 7 + w1.l[0];\n}')
print('int main(void) {\n  for (int i = 0; i < 256; i++) in[i] = i * 37 + (i >> 2);\n  uint64_t h;')
for n in range(N): print(f'  h = 0; for (int k = 0; k < 9; k++) h = h * 1000003 + f{n}(k, in + k, ext + k); printf("{n} %016llx\\n", (unsigned long long)h);')
print('  h = 0; for (int i = 0; i < 256; i++) h = h * 31 + ext[i]; printf("%016llx\\n", (unsigned long long)h);\n}')
