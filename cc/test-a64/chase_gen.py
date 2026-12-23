#!/usr/bin/env python3
# 連結リストをたどるループ（探す・逆順・差し込む・消す・つなぐ・途中で抜ける）の試験を生成する（2026-12-23。run.sh の 8y）:
# 前の番地も持ち越すループ（ir_outssa.c の ir_split_chase）、ループの途中に挟まった外のブロックを後ろへ（ir_gen.c の
# ir_move_exits）、合流の値のレジスタの選び方（ir_regalloc.c の ir_pick_wanted）。
#
#   python3 chase_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 80


def func(k):
    cond = lambda: r.choice(["p->key == k", "p->key > k", "p->val & 1", "p->key % 3 == 0", "(int)s > 5000", "p->next && p->next->key == k", "n == 7"])
    use = lambda: r.choice(["s += p->val;", "s ^= p->key;", "p->val++;", "n++;", "s = s * 3 + (q ? q->val : 1);", "p->key ^= n & 3;",
                            "if (q) q->val += p->key;", "*out += p->val;", "last = p;", "s += last ? last->key : 2;", "s += touch(p);"])
    ex = lambda: r.choice(["{ s += p->val; break; }", "{ s += 11; n += 2; break; }", "return s + p->key;", "goto done;", "{ s -= 3; continue; }",
                           "{ last = p; s += n; break; }"])
    b = []
    for _ in range(r.randint(1, 3)):
        body = [use() for _ in range(r.randint(0, 3))]
        for _ in range(r.randint(0, 2)):
            e = ex()
            body.insert(r.randint(0, len(body)), f"if ({cond()}) {e}")
        t = " ".join(body)
        w = r.randint(0, 6)
        if w == 0:      # 逆順
            b.append(f"q = 0; for (p = h; p;) {{ struct N *t = p->next; p->next = q; {t.replace('continue;', '')} q = p; p = t; }} h = q;" if "break" not in t and "goto" not in t and "return" not in t
                     else f"for (p = h; p; p = p->next) {{ {t} }}")
        elif w == 1:    # 前の番地も持つ
            b.append(f"q = 0; for (p = h; p; q = p, p = p->next) {{ {t} }}")
        elif w == 2:    # 外す
            b.append(f"q = 0; for (p = h; p; q = p, p = p->next) if ({cond()}) {{ if (q) q->next = p->next; else h = p->next; break; }}")
        elif w == 3:    # つなぎの番地でたどる
            b.append(f"for (struct N **l = &h; *l;) {{ p = *l; if ({cond()}) {{ *l = p->next; n++; }} else l = &p->next; {' '.join(x for x in body if 'if (' not in x)} }}")
        elif w == 4:
            b.append(f"p = h; while (p && p->key != k) {{ {t.replace('continue;', '')} q = p; p = p->next; }} s += p ? p->val : -1;")
        elif w == 5:
            b.append(f"p = h; if (p) do {{ {t.replace('continue;', '')} last = q; q = p; p = p->next; }} while (p);")
        else:           # 2 つ先を見る
            b.append(f"{{ struct N *f = h; for (p = h; f && f->next; q = p, p = p->next) {{ f = f->next->next; {t} }} s += p ? p->key : 0; }}")
    body = "\n    ".join(b)
    return f"""static unsigned long f{k}(struct N **hp, int k, long *out) {{
    struct N *h = *hp, *p = h, *q = 0, *last = 0;
    unsigned long s = 0;
    int n = 0;
    {body}
done:
    *hp = h;
    return s * 31 + n + (last ? last->key : 0) + (q ? q->key : 0);
}}
"""


print("""#include <stdio.h>
struct N { struct N *next; int key, val; };
__attribute__((noinline)) static int touch(struct N *p) { return p->val += 2; }
""")
for k in range(N):
    print(func(k))
print("int main(void) {")
for k in range(N):
    print(f"""    for (int t = 0; t < 8; t++) {{
        static struct N a[40]; struct N *h = 0; long o = 0; unsigned long v; int len = t * t % 41 > 40 ? 40 : t * t % 41, c = 0;
        for (int i = 0; i < len; i++) a[i] = (struct N){{h, (i * 7 + t) % 23, i * 3}}, h = &a[i];
        v = f{k}(&h, t * 3, &o);
        for (struct N *p = h; p && c < 50; p = p->next, c++) v = v * 31 + p->key * 7 + p->val;
        printf("{k} %d %lx %ld %d\\n", t, v, o, c);
    }}""")
print("    return 0;\n}")
