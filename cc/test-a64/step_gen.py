#!/usr/bin/env python3
# a[X] と a[X + h] の読み書きの混ざったループの試験を生成する（2026-12-23。run.sh の 8z）: h が必ず 1 以上なら、a[X + h] への
# 書き込みの後も a[X] を読み直さない（ir_loadelim.c の ir_step_apart）。h が 0・負になりうる形も混ぜる（読み直さないと答えが違う）。
#
#   python3 step_gen.py [乱数の種] [関数の数] > 出力ファイル

import random
import sys

r = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 1)
N = int(sys.argv[2]) if len(sys.argv) > 2 else 80


def func(k):
    ty = r.choice(["double", "unsigned", "float", "short", "unsigned long", "unsigned char"])
    it = r.choice(["int", "int", "long"])
    # k の回り方: h が 1 以上とわかるもの・わからないもの
    loop = r.choice([
        "for ({t} k = 0; k < h; k++)", "for ({t} k = 0; k < h; k += 2)", "for ({t} k = 0; k <= h; k++)", "for ({t} k = -2; k < h; k++)",
        "for ({t} k = 1; h > k; k++)", "for ({t} k = 0; k < 6; k++)", "for ({t} k = 5; k >= h; k--)", "for ({t} k = 0; k != 4; k++) if (h > 0)",
        "for ({t} k = 0; k < 5; k++) if (k < h)", "for ({t} k = 0; k < 5; k++) if (!(h <= k))", "for ({t} k = 0; k < 5; k++) if (h > k || k == 2)",
        "for ({t} k = 0; k < 5; k++) if (h >= k)", "for ({t} k = 0; k < 5; k++) if (k < h && n > 3)", "for ({t} k = 0; k < 5; k++) if (h < k) n++; else",
        "for ({t} k = 0; k < 4 && k < h; k++)"]).replace("{t}", it)
    x = r.choice(["i + k", "i + k", "k + i", "i", "k + 4"])
    lo = f"a[{x}]"
    his = [f"a[{x} + h]", f"a[h + {x}]", f"a[{x} + h + 1]", f"a[{x} + h - 1]", f"a[{x} - h]"]
    hi = r.choice(his[:2] + his)
    b = [f"{ty} u = {lo}, v = {hi};"]
    for _ in range(r.randint(2, 5)):
        b.append(r.choice([f"{hi} = u - v;", f"{hi} = v + 3;", f"{lo} += v;", f"s += {lo};", f"s += {hi};", f"{lo} = u + v;", f"b[{x}] = {lo};",
                           f"{r.choice(his)} = {lo} + 1;", f"if (n & 1) {hi} = {lo} + 2;", f"s = s * 3 + {lo} - {hi};"]))
    pre = r.choice(["", "", "h = h / 2;", "h++;", "if (h < 0) h = -h;", "h = n / 3;"])
    ch = r.choice(["", "", "", "h--;", "h ^= 1;"])
    return f"""static double f{k}({ty} *a, {ty} *b, {it} h, int n) {{
    double s = 0;
    {pre}
    for ({it} i = 8; i < 24; i += {r.choice([1, 3, 8])}) {{
        {loop} {{
            {' '.join(b)}
        }}
        {ch}
    }}
    return s;
}}
""", ty


print("#include <stdio.h>\n#include <string.h>\n")
main = []
for k in range(N):
    f, ty = func(k)
    print(f)
    main.append(f"""    for (int h = -6; h <= 6; h++) {{
        static {ty} a[192], b[192]; double v, t = 0;
        for (int i = 0; i < 192; i++) a[i] = (i * 7 + h) % 11, b[i] = 0;
        v = f{k}(a + 96, r_same & ({k} % 5 == 0) ? a + 96 : b + 96, h, h + 9);
        for (int i = 0; i < 192; i++) t = t * 0.75 + a[i] + b[i] * 2.0;
        printf("{k} %d %.9g %.9g\\n", h, v, t);
    }}""")
print("int r_same = 1;\nint main(void) {\n" + "\n".join(main) + "\n    return 0;\n}")
