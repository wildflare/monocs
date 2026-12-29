#!/usr/bin/env python3
# ループの中で変わらない番地への *p op= x（ir_licm.c の ir_promote）と、比べの値の & | ^・? 1 : 0・条件つきの更新
# （ir_simplify.c・ir_ifcvt.c の ir_select_conds）の試験を生成する。重なる番地・狭い型・float・ループの後で使う値も。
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

def main():
    r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 120
    print("#include <stdio.h>\nstatic int gi[8]; static double gd[8];")
    for k in range(n):
        print((promote if k % 2 else bits)(r, k))
    print("typedef long F(void);\nstatic F *fs[] = {" + ", ".join(f"t{k}" for k in range(n)) + "};")
    print('int main(void) {\n  for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++) printf("%u %ld\\n", k, fs[k]());\n}')

main()
