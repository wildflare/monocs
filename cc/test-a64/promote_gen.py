#!/usr/bin/env python3
# ループの中で変わらない番地への *p op= x（ir_licm.c の ir_promote）と、比べの値の & | ^・? 1 : 0・条件つきの更新
# （ir_simplify.c・ir_ifcvt.c の ir_select_conds）、添字の掛け算・数え上げ・CRC の試験を生成する。重なる番地・狭い型・float・ループの後で使う値も。
# GCC と slimcc の出力が同じことを確かめる（run.sh の 8F）
#   python3 promote_gen.py [乱数の種] [関数の数] > t.c
import random
import sys

INT = ["signed char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long", "unsigned long"]

def promote(r, k):
    t = r.choice(INT + ["int", "unsigned", "float", "double"])
    u = r.choice(INT) if r.random() < 0.6 else t
    fp = t in ("float", "double")
    op = r.choice(["+", "-", "*"] if fp or t.startswith("unsigned") else ["+", "-", "^", "|", "&"])     # 符号つきはあふれさせない
    lhs = r.choice(["c[j]", "*c", "c[i * 3 + j]", "g%s[j]" % ("d" if fp else "i"), "s->m", "s->a[j]"])
    st = "struct S%d { %s m; %s a[8]; %s *q; }" % (k, t, t, t)
    if lhs[0] == "g":
        t2 = "double" if fp else "int"
        lhs = "g%s[j]" % ("d" if fp else "i")
    x = r.choice(["b[n]", "b[n] * b[(n + 1) & 15]", "(b[n] + n)", "b[(n * 3) & 15]", "b[n] * (%s)n" % t])
    extra = r.choice(["", "", "x += b[n];", "e[n & 7] = (%s)n;" % t, "x ^= n * 5;", "x += (long)%s;" % lhs, "e[0] += 1;"])
    after = r.choice(["", "x += (long)%s;" % lhs, "x = x * 3 + (long)last;"])
    up = r.choice([f"{lhs} {op}= {x};", f"{lhs} = {lhs} {op} {x};", f"last = {lhs}; {lhs} = last {op} {x};"])
    loop = r.choice(["for (int n = 0; n < N; n++) {", "for (unsigned n = 0; n < (unsigned)N; n++) {", "int n = 0; if (N > 0) do {"])
    end = "} while (++n < N);" if loop.startswith("int n") else "}"
    init = r.choice(["", f"{lhs} = 0;", f"{lhs} = b[i];"])
    alias = r.choice(["c", "c", "c + 1", "c + 8"])
    body = f"{init} {loop} {up} {extra} {end} {after}"
    return f"""{st};
static long f{k}(int N, {t} *c, {t} *e, const {u} *b, struct S{k} *s) {{
  unsigned long x = 0; {t} last = 0;
  for (int i = 0; i < 2; i++) for (int j = 0; j < 3; j++) {{ {body} }}
  return x;
}}
static long t{k}(void) {{
  {t} c[24]; {u} b[16]; struct S{k} s = {{1, {{1, 2, 3, 4, 5, 6, 7, 8}}, 0}};
  unsigned long h = 0;
  for (int N = 0; N < 13; N += N < 3 ? 1 : 4) {{
    for (int i = 0; i < 24; i++) c[i] = ({t})(i * 7 % 11);
    for (int i = 0; i < 16; i++) b[i] = ({u})({'i % 3 - 1' if fp else 'i * 37 % 101'});
    for (int i = 0; i < 8; i++) gi[i] = i, gd[i] = i;
    h = h * 31 + f{k}(N, c, {alias}, b, &s);
    for (int i = 0; i < 24; i++) h = h * 31 + (long)c[i];
    for (int i = 0; i < 8; i++) h = h * 31 + (long)s.a[i] + gi[i] + (long)gd[i];
    h += (long)s.m;
  }}
  return h;
}}
"""

def bits(r, k):
    t = r.choice(INT)
    u = r.choice(["unsigned char", "unsigned short", "unsigned", "unsigned long"])
    def cmp(v):
        c = r.randint(-3, 130)
        if t.startswith("unsigned"):
            c = abs(c)
        c = r.choice([c, c, 0, 1, 255])
        return f"({v} {r.choice(['<', '<=', '>', '>=', '==', '!='])} {c})"
    def e():
        q = r.random()
        if q < 0.35:
            return f"({cmp('a')} {r.choice('&|^')} {cmp('a')})"
        if q < 0.5:
            return f"(({cmp('a')} {r.choice(['&&', '||'])} {cmp('b')}) ? {r.choice(['1 : 0', '0 : 1'])})"
        if q < 0.65:
            m = r.choice([1, 3, 7, 255, 0x7f])
            return f"((a & {m}) {r.choice('^|')} (b & {m}))"
        if q < 0.8:
            return f"({cmp('b')} ? {r.choice(['1 : 0', '0 : 1', '1 : 2', '5 : 0'])})"
        return f"((({u})w >> {r.randint(1, 3)}) & {r.choice([0x7f, 0x7fff, 0x3fff, 0xff, 1])})"
    poly, top = r.choice([(0x4002, 0x8000), (0xa001, 0x8000), (0x1021, 1), (0x8c, 0x80)])
    test = r.choice(["== 1", "", "!= 1", "== 0"])
    n = "    " + r.choice([f"if (y {test}) {{ w ^= {poly}; carry = 1; }} else carry = 0;", f"if (y {test}) w ^= {poly}; carry = y {test};",
                          f"carry = (y {test}) ? {r.choice(['1 : 0', '0 : 1'])}; if (carry) w += {poly};"])
    return f"""static long f{k}({t} a, {t} b, {u} w) {{
  unsigned long x = 0; int carry = 0;
  for ({r.choice(['unsigned char', 'int', 'unsigned'])} i = 0; i < 9; i++) {{
    int y = {e()};
    x = x * 5 + y;
{n}
    w >>= 1;
    if (carry) w |= {top}; else w &= {r.choice([0x7fff, 0x7f, 0xffff])};
    if ({e()}) x += {e()};
    a = ({t})(a * 3 + 1); b = ({t})(b - 7);
  }}
  return x * 7 + w;
}}
static long t{k}(void) {{
  unsigned long h = 0;
  for (int i = -40; i < 300; i += 13) h = h * 31 + f{k}(({t})i, ({t})(i * 5 + 3), ({u})(i * 2654435761u));
  return h;
}}
"""

# 符号なし 32 ビットの添字の掛け算（ir_strength.c の 4.）・狭い型の数え上げ（ir_range.c）・CRC（ir_ifcvt.c の ir_select_chain）
def index(r, k):
    K = r.choice(["N", "N", "w", "7", "(N + 1)", "0xfffffff5u", "3u"])
    base = r.choice(["i", "i * N", "0", "(unsigned)sh", "i + 0xfffffff0u"])
    s0, st = r.choice([(0, 1), (1, 1), (0, 2), (3, 5), ("i", 1), ("0xfffffffau", 1), ("(unsigned)sh", 3)])
    e = r.choice([f"n * {K} + {base}", f"(n + {r.randint(1, 9)}) * {K} + {base}", f"{K} * n", f"(n - 2) * {K} - {base}"])
    use = r.choice(["x += a[(E) & 63];", "x += a[(E) & 63] * a[(i * N + n) & 63];", "x = x * 3 + (E);", "a[(E) & 63] += (int)n; x ^= (E) >> 3;",
                    "if ((E) & 4) x += (E);", "x += (long)(E) << 1; if (x & 1) continue; x += (E) * 5;"]).replace("E", e)
    after = r.choice(["", f"x += a[({K} * i) & 63];"])
    c, o = r.choice([("unsigned char", 0), ("unsigned short", 0), ("signed char", 0), ("short", 0)])[0], r.choice(["<", "<=", "!="])
    lim, stp = r.choice([(8, 1), (255, 1), (254, 1), (127, 1), (250, 7), (100, 3), (1, 1)])
    if o == "!=" or (o == "<=" and lim >= 127) or (c == "signed char" and lim > 100):
        o, stp = "<", 1 if lim > 120 else stp
        lim = min(lim, 120) if c == "signed char" else lim
    if c == "unsigned char" and lim == 250:
        stp = 5
    w1, wt = r.choice([("unsigned short", 16), ("unsigned char", 8), ("unsigned", 32)])
    top = 1 << (wt - 1)
    poly = r.randrange(1, 1 << wt)
    n1 = r.choice([1, 1, 1, 2])
    crc = r.choice([f"b = (d ^ crc) & 1; d >>= 1; if (b == 1) {{ crc ^= {poly}u; ca = 1; }} else ca = 0; crc >>= {n1}; if (ca) crc |= {top}u; else crc &= {top - 1}u;",
                    f"b = crc & 1; if (b) crc ^= {poly}u; crc >>= {n1}; if (b) crc |= {top}u;",
                    f"b = (crc & {r.choice([2, 4, top])}u) != 0; crc = b ? crc ^ {poly}u : crc; crc = crc >> {n1}; crc = b ? crc | {top}u : crc;",
                    f"b = d > {r.randint(1, 99)}; d = d * 5 + 1; if (b) crc ^= {poly}u; crc >>= {n1}; if (b) crc |= {r.choice([top, top | 1, top >> 1])}u;"])
    return f"""static unsigned long f{k}(unsigned N, int *a, unsigned w, short sh, unsigned char d) {{
  unsigned long x = 0; {w1} crc = ({w1})(w * 77u); unsigned b = 0, ca = 0;
  for (unsigned i = 0; i < 3; i++) {{
    unsigned cnt = 0;
    for (unsigned n = {s0}; cnt < N; n += {st}, cnt++) {{ {use} }}
    {after}
    for ({c} q = {r.choice([0, 1, 5])}; q {o} {lim}; q += {stp}) x += q * i;
    for (unsigned char q = 0; q < {r.choice([8, 16, 3])}; q++) {{ {crc} }}
    x = x * 31 + crc + ca + b;
  }}
  return x;
}}
static long t{k}(void) {{
  int a[64]; unsigned long h = 0;
  for (int i = 0; i < 64; i++) a[i] = i * 13 % 37;
  for (unsigned N = 0; N < 12; N += N < 3 ? 1 : 4)
    for (unsigned w = 1; w < 4000000000u - 1500000001u; w = w * 3 + 1500000001u % 97)
      h = h * 31 + f{k}(N, a, w, (short)(w - 9), (unsigned char)w);
  for (int i = 0; i < 64; i++) h = h * 31 + (unsigned)a[i];
  return (long)h;
}}
"""

def main():
    r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 120
    print("#include <stdio.h>\nstatic int gi[8]; static double gd[8];")
    for k in range(n):
        print([bits, promote, index][k % 3](r, k))
    print("typedef long F(void);\nstatic F *fs[] = {" + ", ".join(f"t{k}" for k in range(n)) + "};")
    print('int main(void) {\n  for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++) printf("%u %ld\\n", k, fs[k]());\n}')

main()
