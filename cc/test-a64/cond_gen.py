#!/usr/bin/env python3
# 条件の中の ?:・カンマ・代入・型変換の入れ子（ir_expr.c の ir_cond。(x = v, 1) : 0 の形を値にせずに分岐へ）、goto *p の
# 振り分け（ir_emit_inst.c の IR_BR）、途中の return（ir_emit_ret）、構造体の配列の番地（ir_fold_add_mul）の試験を生成する。
# GCC と slimcc の出力が同じことを確かめる（run.sh の 8H）
#   python3 cond_gen.py [乱数の種] [関数の数] > t.c
import random
import sys

def fn(r, k):
    vs = ["a", "b", "c", "n"]
    ds = ["x", "y"]
    size = r.choice([3, 5, 6, 7, 9, 10, 12, 24, 40])
    def val():
        return r.choice(vs + [str(r.randint(-5, 9)), f"s[(unsigned){r.choice(vs)} % 6].m", f"s[(unsigned){r.choice(vs)} % 6].z[1]"])
    def asg():
        q = r.random()
        if q < 0.45:
            return f"{r.choice(ds)} = {val()} * 0.5"
        if q < 0.6:
            return f"trace({r.randint(0, 99)})"
        return f"{r.choice(vs[:3])} {r.choice(['=', '+=', '^='])} {val()}"
    def cond(d):
        q = r.random()
        if d == 0 or q < 0.2:
            return r.choice([f"{val()} {r.choice(['<', '>', '==', '!=', '<=', '>='])} {val()}", f"({val()} & {r.choice([1, 2, 4])})", f"{r.choice(ds)} > {val()}", val(),
                             r.choice(ds), "0", "1"])
        if q < 0.55:
            arm = lambda: r.choice([f"(({asg()}), {r.choice(['1', '0', '1', cond(d - 1)])})", "0", "1", f"({cond(d - 1)})"])
            return f"(({cond(d - 1)}) ? {arm()} : {arm()})"
        if q < 0.7:
            return f"(({cond(d - 1)}) {r.choice(['&&', '||'])} ({cond(d - 1)}))"
        if q < 0.78:
            return f"!({cond(d - 1)})"
        if q < 0.9:     # 小数から狭い型・符号なしへの変換は、範囲を外れると未定義なので _Bool・double だけ
            c = cond(d - 1)
            t = ['_Bool', 'double'] if c in ds else ['long', '_Bool', 'int', 'unsigned char', 'short', 'double', 'unsigned long']
            return f"({r.choice(t)})({c})" if c in ds or not any(f"({t2})" in c for t2 in ['double']) else c
        return f"(({asg()}), ({cond(d - 1)}))"
    def act():
        return r.choice([f"{asg()};", f"r = r * 7 + {val()};", f"r += (long)({r.choice(ds)} * 2);", f"if ({cond(1)}) return r + {k};"])
    nop = 5
    ops = []
    for i in range(nop):
        ops.append(f"  L{i}: {{ double x{i} = 0; if ({cond(2)}) {{ {act()} }} else {{ {act()} }} {r.choice(['while (%s && lim-- > 0) { %s }' % (cond(1), act()), act(), ''])} }} NEXT;")
    init = "double x = 1, y = 2;"
    return f"""struct S{k} {{ int m; int z[{size - 1}]; }};
static long f{k}(int a, int b, int c, const unsigned char *pc, struct S{k} *s) {{
  static const void *const t[] = {{&&L0, &&L1, &&L2, &&L3, &&L4, &&done}};
  long r = 0; int n = 0, lim = 20; {init}
#define NEXT if (++n > 30) goto done; goto *t[*pc++]
  NEXT;
{chr(10).join(ops)}
done:
#undef NEXT
  return r * 3 + a + b * 5 + c * 7 + (long)x + (long)(y * 3);
}}
static long t{k}(void) {{
  struct S{k} s[6]; long h = 0;
  for (int i = 0; i < 6; i++) {{ s[i].m = i * 3 - 4; for (int j = 0; j < {size - 1}; j++) s[i].z[j] = i + j * 2; }}
  for (int i = 0; i < 40; i++) {{
    unsigned char pc[40]; unsigned u = i * 2654435761u + {r.randint(1, 999)};
    for (int j = 0; j < 39; j++) {{ u = u * 1103515245 + 12345; pc[j] = (u >> 16) % 11 == 10 ? 5 : (u >> 16) % 5; }}
    pc[39] = 5;
    h = h * 31 + f{k}(i - 9, i % 7, i * i % 23, pc, s);
  }}
  return h;
}}
"""

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
n = int(sys.argv[2]) if len(sys.argv) > 2 else 60
print("#include <stdio.h>\nstatic long tr;\n__attribute__((noinline)) static int trace(int v) { tr = tr * 13 + v; return v & 1; }")
for k in range(n):
    print(fn(r, k))
print("typedef long F(void);\nstatic F *fs[] = {" + ", ".join(f"t{k}" for k in range(n)) + "};")
print('int main(void) {\n  for (unsigned k = 0; k < sizeof fs / sizeof *fs; k++) { long v = fs[k](); printf("%u %ld %ld\\n", k, v, tr); }\n}')
