#!/usr/bin/env python3
# 状態を持つ switch のループ（ir_fsm.c の ir_thread_states）の試験を生成する。状態ごとに、読んだ文字で次の状態を決める関数を
# 乱数で作る: if・else if の入れ子、? :、落ちる流れ、continue・return、状態をそのままにする道、変数から決まる状態、default の
# ある・ない、ループの後で使う値、内側のループ。GCC と slimcc の出力が同じことを確かめる（run.sh の 8E）
#   python3 fsm_gen.py [乱数の種] [関数の数] > t.c
import random
import sys

def cond(r):
    c = r.choice(["c == %d", "c != %d", "c < %d", "c > %d"]) % r.randint(0, 15)
    k = r.random()
    if k < 0.2:
        a = r.randint(0, 9)
        return f"(c >= {a}) & (c <= {a + r.randint(0, 6)}) ? 1 : 0"
    if k < 0.35:
        a = r.randint(1, 9)
        return f"(c < {a}) | (c > {a + r.randint(0, 5)})"
    if k < 0.5:
        return f"{c} && (n & {r.choice([1, 2, 4])})"
    return c

def body(r, ns, vals, depth):
    out = []
    for _ in range(r.randint(0, 2)):
        out.append(r.choice(["cnt[%d]++;" % r.randint(0, 7), "n += c;", "n = n * 3 + %d;" % r.randint(0, 9), "last = c;",
                             "cnt[s & 7] += n;", "acc ^= n + last;", "for (int k = 0; k < (c & 3); k++) acc += k ^ n;"]))
    k = r.random()
    if depth and k < 0.55:
        out.append(f"if ({cond(r)}) {{ {body(r, ns, vals, depth - 1)} }}")
        if r.random() < 0.75:
            out.append(f"else {{ {body(r, ns, vals, depth - 1)} }}")
    elif k < 0.85:
        out.append(f"s = {r.choice(vals)};")
    elif k < 0.89:
        out.append(f"s = {cond(r)} ? {r.choice(vals)} : {r.choice(vals)};")
    elif k < 0.92:
        out.append(f"s = tab[c & 7];")
    elif k < 0.94:
        out.append("continue;")
    elif k < 0.95:
        out.append("return acc + n;")
    if r.random() < 0.3:
        out.append("cnt[%d] += s;" % r.randint(0, 7))
    return " ".join(out)

def func(r, k):
    ns = r.randint(6, 11)
    base = r.choice([0, 0, 0, 1, -2, 5, 100])
    vals = list(range(base, base + ns))
    ty = r.choice(["int", "int", "unsigned", "long", "enum E", "short", "unsigned char"])
    if base < 0 and ty in ("unsigned", "unsigned char", "enum E"):
        ty = "int"
    cases = []
    for v in vals:
        if r.random() < 0.1:
            continue
        cases.append(f"    case {v}: {body(r, ns, vals, 3)}" + ("" if r.random() < 0.12 else " break;"))
    if r.random() < 0.5:
        cases.insert(r.randint(0, len(cases)), f"    default: {body(r, ns, vals, 1)} break;")
    stop = r.choice(["", f" && s != {r.choice(vals)}"])
    form = r.randint(0, 3)
    tail = r.choice(["", "n ^= s;", "cnt[7] += c;"])
    head = r.choice(["", f"if (c == {r.randint(10, 15)}) {{ p++; break; }}"])
    sw = "switch (s) {\n" + "\n".join(cases) + "\n    }"
    if form == 0:
        loop = f"for (; *p != 255{stop}; p++) {{ c = *p; {head}\n    {sw}\n    {tail} }}"
    elif form == 1:
        loop = f"while ((c = *p++) != 255{stop}) {{ {head}\n    {sw}\n    {tail} }}"
    elif form == 2:
        loop = f"for (int i = 0; i < 64{stop}; i++) {{ c = p[i]; if (c == 255) break;\n    {sw}\n    {tail} }}"
    else:
        loop = f"do {{ c = *p++; if (c == 255) break;\n    {sw}\n    {tail} }} while (1{stop});"
    return (f"static long f{k}(const unsigned char *p, int *cnt) {{\n  {ty} s = {r.choice(vals)}; int c = 0; unsigned n = 1, last = 0, acc = 0;\n"
            f"  static const {'int' if ty == 'enum E' else ty} tab[8] = {{ {', '.join(str(r.choice(vals)) for _ in range(8))} }};\n  (void)tab;\n  {loop}\n"
            f"  return acc * 7L + n + last * 3L + (long)s * 1000 + c;\n}}\n")

def main():
    r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 120
    with sys.stdout as f:
        f.write("#include <stdio.h>\nenum E { E0, E_BIG = 200 };\n")
        for k in range(n):
            f.write(func(r, k))
        f.write("typedef long F(const unsigned char *, int *);\nstatic F *fs[] = {" + ", ".join(f"f{k}" for k in range(n)) + "};\n")
        f.write("""int main(void) {
  unsigned x = 12345;
  for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++)
    for (int t = 0; t < 40; t++) {
      unsigned char b[70]; int cnt[8] = {0};
      int len = t % 64;
      for (int i = 0; i < 70; i++) { x = x * 1103515245 + 12345; b[i] = i < len ? (x >> 16) % 16 : 255; }
      unsigned long v = fs[k](b, cnt);
      for (int i = 0; i < 8; i++) v = v * 31 + cnt[i];
      printf("%u %d %ld\\n", k, t, (long)v);
    }
}
""")

main()
