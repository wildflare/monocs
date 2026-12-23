#!/usr/bin/env python3
# 構造体の複合リテラルの代入（*p = (T){...}。ir_literal.c）の試験を生成する。大きさ・メンバーの種類の違う構造体、写す先を
# 読む右辺、重なるポインタ、ビットフィールド、間の呼び出し・分岐・ループ、番地が漏れるもの。GCC と同じ出力になること。
#   python3 lit_gen.py 乱数の種 [関数の数]
import random
import sys

r = random.Random(int(sys.argv[1]))
nfn = int(sys.argv[2]) if len(sys.argv) > 2 else 60
TY = ["char", "unsigned char", "short", "unsigned short", "int", "unsigned", "long", "float", "double"]
print("""#include <stdio.h>
#include <string.h>
#define NI __attribute__((noinline))
static unsigned h = 1; static int gv = 3;
static void add(long v) { h = (h ^ (unsigned)v ^ (unsigned)(v >> 32)) * 16777619u; h ^= h >> 13; }
static NI int ext(int *p, int k) { if (p) *p += k; gv += k; return gv & 1023; }""")
ST = []
for s in range(6):
    m = []
    for i in range(r.randint(4, 9)):
        k = r.random()
        if k < 0.3:
            m.append((f"m{i}", "int" if r.random() < 0.5 else "unsigned", r.randint(1, 15), 0))
        elif k < 0.45:
            m.append((f"m{i}", r.choice(TY), 0, r.randint(2, 5)))
        else:
            m.append((f"m{i}", r.choice(TY), 0, 0))
    m.append(("i0", "int", 0, 0))
    m.append(("pad", "long", 0, r.randint(3, 9)))
    ST.append(m)
    print("typedef struct {", " ".join(f"{t} {n}" + (f" : {b}" if b else "") + (f"[{a}]" if a else "") + ";" for n, t, b, a in m), f"}} T{s};")
    print(f"static void add{s}(T{s} *p) {{", " ".join(f"for (int i = 0; i < {a}; i++) add((long)p->{n}[i]);" if a else f"add((long)p->{n});" for n, t, b, a in m), "}")
    print(f"static void init{s}(T{s} *p, int k) {{ memset(p, 0, sizeof *p);", " ".join(f"for (int i = 0; i < {a}; i++) p->{n}[i] = (k * 7 + i * 5 + {j}) % 100;" if a else f"p->{n} = (k * 3 + {j}) % 90;" for j, (n, t, b, a) in enumerate(m)), "}")


def rd(m, p):
    n, t, b, a = r.choice(m)
    return f"(int){p}->{n}[{r.randrange(a)}]" if a else f"(int){p}->{n}"


def ex(m, d=2):
    k = r.random()
    if d == 0 or k < 0.35:
        return r.choice([rd(m, "p"), rd(m, "p"), rd(m, "q"), "x", "i", str(r.randint(0, 99))])
    if k < 0.75:
        return f"({ex(m, d - 1)} {r.choice('+-^&|')} {ex(m, d - 1)})"
    if k < 0.83:
        return f"ext({r.choice(['0', '&p->i0', '&q->i0'])}, {r.randint(1, 5)})"
    if k < 0.92:
        return f"({ex(m, d - 1)} > {ex(m, 0)} ? {ex(m, d - 1)} : {ex(m, 0)})"
    return f"({ex(m, d - 1)} >> {r.randint(1, 4)})"


def lit(s, m):
    e = []
    call = False
    for n, t, b, a in r.sample(m, r.randint(1, len(m))):
        v = ex(m)
        while call and "ext(" in v:         # 評価の順が決まっていないので、呼び出しは 1 つまで（ほかの項は大域の値を読まない）
            v = ex(m)
        if "ext(" in v:
            v = "ext(0, 2)"
            call = True
        e.append(f".{n}[{r.randrange(a)}] = ({t})({v} & 127)" if a else f".{n} = {v} & 127")
    return f"(T{s}){{{', '.join(e)}}}"


which = []
for n in range(nfn):
    s = r.randrange(6)
    which.append(s)
    m = ST[s]
    b = []
    for _ in range(r.randint(1, 4)):
        k = r.random()
        d = r.choice(["p", "q"])
        if k < 0.6:
            b.append(f"*{d} = {lit(s, m)};")
        elif k < 0.7:
            b.append(f"if ({ex(m, 1)} & 1) *{d} = {lit(s, m)}; else {d}->i0 = x;")
        elif k < 0.78:
            b.append(f"x += (*{d} = {lit(s, m)}).i0;")
        elif k < 0.86:
            b.append(f"{{ T{s} *u = &{lit(s, m)}; u->i0 += x; *{d} = *u; x += ext(&u->i0, 1) + u->i0; }}")
        elif k < 0.93:
            b.append(f"{{ T{s} u = {lit(s, m)}; u.i0 ^= x; *{d} = u; }}")
        else:
            b.append(f"p[i] = {lit(s, m)};")
    print(f"static NI int f{n}(T{s} *p, T{s} *q, int x) {{ for (int i = 0; i < 2; i++) {{ {' '.join(b)} }} return x; }}")
print("int main(void) {")
for n, s in enumerate(which):
    print(f"  {{ static T{s} a[4]; for (int k = 0; k < 3; k++) {{ for (int i = 0; i < 4; i++) init{s}(&a[i], k * 5 + i);"
          f" add(f{n}(a, a + k % 3, k * 11)); for (int i = 0; i < 4; i++) add{s}(&a[i]); }} printf(\"{n} %08x\\n\", h); h = 1; gv = 3; }}")
print("}")
