# 1 バイトずつの読み書きをまとめる段（ir_bytes.c）の試験を作る。GCC と同じ結果になること
#   python3 bytes_gen.py SEED > t.c
# 読む: いろいろな番地の形・型・並び（正しい順、逆順、少しだけ違うもの）・間に書き込みを挟む。書く: 値を分けて・定数・途中で読む・重なる
import random, sys
R = random.Random(int(sys.argv[1]))
out = ['#include <stdio.h>', '#include <string.h>', '#include <stdint.h>',
       'static unsigned char m[256]; static unsigned long long H = 1469598103934665603ull;',
       'static void h(unsigned long long v) { H = (H ^ v) * 1099511628211ull; H ^= H >> 29; }',
       'struct S { uint8_t a, b, c, d; int8_t e, f; uint16_t g; uint8_t i[8]; };',
       'static void fill(int s) { for (int i = 0; i < 256; i++) m[i] = (unsigned)(i * 167 + s * 91) >> (s & 3) ^ i * 7; }']
calls = []

def addr(k):        # (前の宣言, k 番目の要素を読む式を作る関数)
    f = R.choice(['p', 'pi', 'pos', 'upos', 'glob', 'local', 'mix'])
    o = R.randrange(0, 40)
    return {'p': lambda i: f'p[{o + i}]', 'pi': lambda i: f'p[n * 4 + {o + i}]', 'pos': lambda i: f'p[n + {i}]',
            'upos': lambda i: f'p[un + {i}]', 'glob': lambda i: f'm[{o + i}]', 'local': lambda i: f'l[{(o + i) % 48}]',
            'mix': lambda i: f'(p + n)[{i}]' if i & 1 else f'*(p + n + {i})'}[f]

def reader(id):
    n = R.choice([2, 2, 4, 4, 4, 8, 8, 3])
    rt = R.choice(['int', 'unsigned', 'uint16_t', 'long', 'uint64_t', 'int16_t'])
    el = R.choice(['uint8_t'] * 5 + ['int8_t', 'uint16_t'])
    w = 2 if el == 'uint16_t' else 1
    n = min(n, 8 // w)
    at = addr(0)
    order = list(range(n))
    k = R.random()
    if k < .45: order.reverse()
    elif k < .55: R.shuffle(order)
    if R.random() < .1: order[R.randrange(n)] = R.randrange(n)
    ct = 'uint64_t' if n * w > 4 or R.random() < .2 else R.choice(['uint32_t', 'int', 'unsigned'])
    terms = []
    for i, src in enumerate(order):
        t = at(src)
        if el == 'int8_t' and R.random() < .8: t = f'({t} & 255)'
        if ct in ('int', 'unsigned', 'uint32_t') and el == 'int8_t': t = f'(unsigned){t}'
        if ct == 'uint64_t' and el == 'int8_t': t = f'(uint64_t){t}'
        if R.random() < .15 and el == 'uint8_t': t = f'({t} & 0xff)'
        s = i * 8 * w
        if ct == 'int' and s == 24: terms.append(f'(int)((unsigned){t} << 24)' if R.random() < .5 else f'((unsigned){t} << 24)')
        elif s: terms.append(f'(({ct}){t} << {s})')
        else: terms.append(f'({ct}){t}' if R.random() < .5 else t)
    if ct == 'int' and el == 'int8_t': terms = [f'(unsigned)({t})' for t in terms]
    R.shuffle(terms)
    split = R.random() < .3 and len(terms) > 2
    op = R.choice(['|', '|', '|', '^', '+'])
    if op == '+': terms = [f'(uint64_t)({t})' if ct == 'uint64_t' else f'(unsigned)({t})' for t in terms]
    if split:
        c = R.randrange(1, len(terms))
        mid = R.choice(['', 'q[n & 31] = 77;', 'm[200] = 5;', f'q[{R.randrange(48)}] ^= 3;', 'h(1);', 'g = q[1];'])
        body = f'{ct} v = {f" {op} ".join(terms[:c])}; {mid} v = v {op} {f" {op} ".join(terms[c:])}; return ({rt})v ^ g;'
    else:
        body = f'return ({rt})({f" {op} ".join(terms)}) ^ g;'
    ptr = f'const {el} *p' ; loc = f'{el} l[48]; memcpy(l, p, sizeof l); int g = 0;'
    body = body.replace('m[', f'(({el} *)m)[') if el != 'uint8_t' else body
    out.append(f'__attribute__((noinline)) static {rt} r{id}({ptr}, int n, size_t un, unsigned char *q) {{ {loc} {body} }}')
    for s in range(3):
        a = R.randrange(0, 32) * w
        calls.append(f'  fill({R.randrange(9)}); h(r{id}((const void *)(m + {a}), {R.randrange(12)}, {R.randrange(12)}, m + {R.randrange(100)})); for (int i = 0; i < 256; i += 8) {{ uint64_t t; memcpy(&t, m + i, 8); h(t); }}')

def writer(id):
    out_, n = [], R.choice([2, 4, 4, 8, 8, 12])
    at = addr(0)
    vt = R.choice(['uint32_t', 'uint64_t', 'int', 'uint16_t', 'int64_t'])
    bits = {'uint32_t': 32, 'uint64_t': 64, 'int': 32, 'uint16_t': 16, 'int64_t': 64}[vt]
    kind = R.choice(['le', 'be', 'be', 'const', 'mixed', 'struct', 'half'])
    st = []
    if kind == 'struct':
        for f in R.sample(['a', 'b', 'c', 'd', 'e', 'f', 'g', 'i[0]', 'i[1]', 'i[2]', 'i[3]', 'i[4]'], R.randrange(4, 12)):
            st.append(f's->{f} = {R.choice(["0", "1", "255", "v", "v >> 8", "-1"])};')
    elif kind == 'half':
        o = R.randrange(20)
        st = [f'((uint16_t *)q)[{o + i}] = v >> {i * 16 % bits};' for i in range(R.choice([2, 4]))]
    else:
        for i in range(n):
            sh = (i if kind == 'le' else n - 1 - i) * 8 % bits
            e = f'v >> {sh}' if kind in ('le', 'be') else str(R.randrange(256)) if kind == 'const' else R.choice([f'v >> {sh}', 'w', str(i), f'p[{i}]'])
            st.append(f'{at(i).replace("l[", "q[").replace("p[", "q[").replace("(p", "(q")} = {e};')
        if at(0).startswith('m'): pass
    if R.random() < .3: R.shuffle(st)
    if R.random() < .35: st.insert(R.randrange(len(st) + 1), R.choice(['g += q[n];', 'q[n + 1] = 9;', 'h(2);', 'g ^= q[3] << 1;', 's->d = 4;', '*(volatile unsigned char *)(q + 2) = 6;']))
    b = ' '.join(st)
    out.append(f'__attribute__((noinline)) static int w{id}(unsigned char *q, {vt} v, int n, size_t un, unsigned char w, const unsigned char *p) {{ int g = 0; struct S *s = (void *)q; (void)s; {b.replace("*(q", "*(unsigned char *)(q") } return g; }}')
    for s in range(3):
        calls.append(f'  fill({R.randrange(9)}); h(w{id}(m + {R.randrange(0, 40) * 2}, ({vt}){R.getrandbits(64)}ull, {R.randrange(12)}, {R.randrange(12)}, {R.randrange(256)}, m + {R.randrange(60)})); for (int i = 0; i < 256; i += 8) {{ uint64_t t; memcpy(&t, m + i, 8); h(t); }}')

def swapper(id):
    t, n = R.choice([('uint32_t', 4), ('uint64_t', 8), ('uint16_t', 2), ('int', 4)])
    ms = []
    for i in range(n):
        d = (n - 1 - i) * 8 - i * 8
        u = 'uint64_t' if n == 8 else 'uint32_t'
        ms.append(f'((({u})x {"<<" if d > 0 else ">>"} {abs(d)}) & ({u})0x{255 << (8 * (n - 1 - i)):x}{"ull" if n == 8 else ""})')
    if R.random() < .2: ms.pop()
    R.shuffle(ms)
    out.append(f'__attribute__((noinline)) static {t} s{id}({t} x) {{ return {" | ".join(ms)}; }}')
    for s in range(3): calls.append(f'  h(s{id}(({t}){R.getrandbits(64)}ull));')

def mixer(id):          # 計算した値どうし・読んだ値と計算した値を、バイトごとに合わせる
    n = R.choice([2, 4, 8])
    u = 'uint64_t' if n == 8 else 'uint32_t'
    src = ['x', 'y', '(x + y)', 'p[3]', 'p[n]', '(x * 3)', '(y - 1)']
    if R.random() < .4: src = R.sample(src, 2)
    ts = []
    for i in range(n):
        k = R.choice([i, n - 1 - i])
        e = R.choice(src)
        ts.append(f'((({u}){e} >> {8 * k} & 255) << {8 * i})' if R.random() < .7 else f'(({u})(uint8_t){e} << {8 * i})')
    w = 32 if n == 8 else 16
    if R.random() < .3: ts = [f'(({u})x << {w})', f'({u})(uint{w}_t)y'] if n > 2 else ts
    out.append(f'__attribute__((noinline)) static {u} x{id}({u} x, {u} y, const unsigned char *p, int n) {{ return {" | ".join(ts)}; }}')
    for s in range(3): calls.append(f'  h(x{id}(({u}){R.getrandbits(64)}ull, ({u}){R.getrandbits(64)}ull, m + {R.randrange(90)}, {R.randrange(9)}));')

for i in range(60):
    if i % 3 == 0: mixer(i)
    reader(i)
    writer(i)
    if i % 4 == 0: swapper(i)
print('\n'.join(out))
print('int main(void) {')
for i, c in enumerate(calls):
    print(c)
    if i % 12 == 11: print(f'  printf("{i} %llx\\n", H);')
print('  printf("%llx\\n", H); return 0; }')
