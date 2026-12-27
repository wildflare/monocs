# 整数の計算が長く続くループ（割り当て前の並べ替え ir_presched.c）の試験を作る。GCC と同じ結果になること
#   python3 intblock_gen.py SEED > t.c
import random, sys
R = random.Random(int(sys.argv[1]))
print('#include <stdio.h>\n#include <stdint.h>\nstatic uint32_t A[64], B[64]; static uint64_t W[64]; static uint8_t C[64]; static int I[64];')
N = 24
def rhs(vs, idx):
    a, b, c = R.choice(vs), R.choice(vs), R.choice(vs)
    k = R.randrange(1, 31)
    return R.choice([f'{a} + {b}', f'{a} ^ {b}', f'{a} - {b}', f'({a} & {b}) | (~{a} & {c})', f'{a} << {k} | {a} >> {32 - k}', f'({a} ^ {b}) << {k} | ({a} ^ {b}) >> {32 - k}',
        f'{a} * {b}', f'{a} * {b} + {c}', f'{a} + ({b} >> {k})', f'{a} ^ ({b} << {k})', f'{a} & 0x{R.getrandbits(32):x}u', f'A[{idx()}]', f'A[{idx()}] + {a}', f'(uint32_t)W[{idx()}] ^ {b}',
        f'C[{idx()}] << 8 | C[{idx()}]', f'(uint32_t)((uint64_t){a} * {b} >> 32)', f'p[{idx()}] + {c}', f'(uint32_t)I[{idx()}] - {a}', f'{a} > {b} ? {c} : {a}' if R.random() < .3 else f'{a} | {c}'])
for f in range(N):
    nv = R.choice([4, 6, 8, 12, 16, 20])
    vs = [f'v{i}' for i in range(nv)]
    def idx():
        return R.choice(['i', 'i + 1', 'i & 31', '(i * 3) & 63', str(R.randrange(64)), f'({R.choice(vs)} & 63)', '(i ^ 5) & 63'])
    print(f'__attribute__((noinline)) static uint64_t f{f}(uint32_t *p, uint32_t *q, int n, uint32_t s) {{')
    print('  uint32_t ' + ', '.join(f'{v} = s * {R.getrandbits(16) | 1}u + {i}' for i, v in enumerate(vs)) + ';')
    print('  for (int i = 0; i < n; i++) {')
    if R.random() < .35:        # 同じ計算が何組も並ぶ（ChaCha20 の形）
        for r in range(2):
            for q in range(nv // 4):
                a, b, c, d = (vs[(q + r * k) % (nv // 4) + k * (nv // 4)] for k in range(4))
                for x, y, z, k in ((a, b, d, 16), (c, d, b, 12), (a, b, d, 8), (c, d, b, 7)):
                    print(f'    {x} += {y}; {z} ^= {x}; {z} = {z} << {k} | {z} >> {32 - k};')
    for k in range(R.randrange(8, 60)):
        r = R.random()
        if r < .72: print(f'    {R.choice(vs)} {R.choice(["=", "=", "+=", "^="])} {rhs(vs, idx)};')
        elif r < .8: print(f'    A[{idx()}] = {R.choice(vs)};')
        elif r < .85: print(f'    q[{idx()}] ^= {R.choice(vs)};')
        elif r < .9: print(f'    W[{idx()}] {R.choice(["=", "+="])} (uint64_t){R.choice(vs)} * {R.choice(vs)};')
        elif r < .94: print(f'    C[{idx()}] = {R.choice(vs)};')
        elif r < .97: print(f'    I[{idx()}] = (int)({R.choice(vs)} >> 1);')
        else: print(f'    if ({R.choice(vs)} & 1) {R.choice(vs)}++;')
    print('  }\n  return ' + ' ^ '.join(f'(uint64_t){v} << {i % 33}' for i, v in enumerate(vs)) + ';\n}')
print('int main(void) {\n  for (int i = 0; i < 64; i++) A[i] = i * 2654435761u, B[i] = i * 40503u + 7, W[i] = i * 0x9e3779b97f4a7c15ull, C[i] = i * 37, I[i] = i * 77 - 999;')
for f in range(N):
    for n in (0, 1, 7, 62):
        print(f'  printf("{f} %llx\\n", (unsigned long long)f{f}({R.choice(["A", "B"])}, {R.choice(["A", "B", "B"])}, {n}, {R.getrandbits(31)}u));')
print('  uint64_t h = 0; for (int i = 0; i < 64; i++) h = h * 31 + A[i] + B[i] + W[i] + C[i] + (unsigned)I[i];\n  printf("%llx\\n", (unsigned long long)h);\n  return 0;\n}')
