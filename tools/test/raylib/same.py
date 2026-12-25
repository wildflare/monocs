#!/usr/bin/env python3
# same.py A.raw B.raw LIST: same.c の描いた絵を場面ごとに比べる（計算の最後の桁の違いで、ふちの点が少し違うのはよい）
import re, sys
import numpy as np
a, b = (np.fromfile(p, np.uint8) for p in sys.argv[1:3])
at = bad = 0
if len(a) != len(b): sys.exit(f'FAIL  sizes {len(a)} {len(b)}')
for line in open(sys.argv[3]):
    if line.startswith('all frames'): continue
    name, w, h = re.match(r'(.*) (\d+)x(\d+) ', line).groups()
    n = int(w) * int(h)
    d = np.abs(a[at:at + n * 4].astype(int) - b[at:at + n * 4]).reshape(n, 4).max(1); at += n * 4
    ok = (d > 2).mean() < 0.002
    bad += not ok
    print(f'{"ok   " if ok else "FAIL "} {name}: {(d > 2).sum()} of {n} points differ')
sys.exit(bad > 0 or at != len(a))
