#!/usr/bin/env python3
# BASIC の絵の試験: 乱数で作ったプログラム（絵・文字・画面の送り・切り取りと貼り付け）を、
#   1. 文ごとに端末へ出しながら（SLEEP を挟んで） 2. 最後にまとめて出して
# 端末の代わり（sixterm.py）の終わりの画面が、文字も絵の点も同じになるか
#   gfx_test.py BASIC [数 [種]]
import sys, random, tempfile, os, concurrent.futures as cf
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sixterm

def program(r, size):
    n = r.choice([0, 3, 4, 4]); s = ['SCREEN %d:CLS 3' % n, 'DIM B%(6000)']
    w, h = {0: (640, 200), 3: (640, 400), 4: (size[0] * 8, size[1] * 16)}[n]; s.append(f'IF GWIDTH<>{w} OR GHEIGHT<>{h} THEN PRINT "SIZE":END')
    pt = lambda: '(%d,%d)' % (r.randint(-20, w + 20), r.randint(-20, h + 20))
    for _ in range(r.randint(8, 25)):
        k = r.randrange(13); c = r.randrange(8)
        if k == 0: s.append(f'LINE {pt()}-{pt()},{c}')
        elif k == 1: s.append(f'LINE {pt()}-{pt()},{c},' + r.choice(['B', 'BF', 'BF']))
        elif k == 2: s.append(f'CIRCLE {pt()},{r.randint(0, 150)},{c}' + r.choice(['', ',,,,F', ',-1,-3,,F,2', ',.5,4,.3']))
        elif k == 3: s.append(f'PAINT {pt()},{c},{r.randrange(8)}')
        elif k == 4: s.append('LOCATE %d,%d:COLOR %d:PRINT "%s";' % (r.randrange(75), r.randrange(29), r.randint(1, 7), r.choice(['HELLO', 'a b  c', '     ', '日本 語', 'X' * 40])))
        elif k == 5: s.append('LOCATE 0,%d:PRINT "line":PRINT "two"' % r.randint(20, 29))
        elif k == 6: s.append(r.choice(['CLS', 'CLS 2', 'CLS 3', 'COLOR=(%d,%d)' % (c, r.randrange(8))]))
        elif k in (7, 8):
            x, y = r.randint(0, w - 80), r.randint(0, h - 70)
            s.append(f'GET@ ({x},{y})-({x + r.randint(0, 70)},{y + r.randint(0, 60)}),B%:PUT@ {pt()},B%' + r.choice(['', ',PSET', ',OR', ',AND', ',PRESET']))
        elif k == 9: s.append(f'PSET {pt()},{c}')
        elif k == 10 and r.random() < 0.3:      # 広さを変える（出ていた絵は全部消える）
            n = r.choice([0, 3, 4]); w, h = {0: (640, 200), 3: (640, 400), 4: (size[0] * 8, size[1] * 16)}[n]; s.append('SCREEN %d' % n)
        else: s.append(f'LINE -{pt()},{c}')
    return s

def one(basic, seed):
    r = random.Random(seed); size = r.choice([(100, 30), (80, 25), (120, 40), (80, 24), (60, 20)]); s = program(r, size); cell = r.choice([(10, 20), (8, 16), (9, 19), (6, 12)]); sixel = r.random() < 0.75
    got = []
    for wait in ('SLEEP .04', ''):
        with tempfile.NamedTemporaryFile('w', suffix='.bas') as f:
            for i, l in enumerate(s): f.write('%d %s\n' % (10 + i, l + (':' + wait if wait else '')))
            f.write('900 COLOR 7:SLEEP 9\n'); f.flush()
            got.append(sixterm.run([basic, f.name], size, cell, 2.6, [], sixel))
    a, b = got
    ok = np.array_equal(np.maximum(a.img, 0), np.maximum(b.img, 0)) and a.text == b.text and 'SIZE' not in ''.join(a.text[0])
    return seed, ok, '\n'.join(s), size, cell, sixel, a, b

if __name__ == '__main__':
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 40; first = int(sys.argv[3]) if len(sys.argv) > 3 else 1; bad = 0
    with cf.ProcessPoolExecutor(8) as ex:
        for seed, ok, s, size, cell, sixel, a, b in ex.map(one, [sys.argv[1]] * n, range(first, first + n)):
            if not ok:
                bad += 1
                if bad == 1:
                    print('NG: 種', seed, size, cell, sixel); print(s); a.png('/tmp/gfx_a.png'); b.png('/tmp/gfx_b.png')
    print('ok: basic の絵 %d 通り' % n if not bad else f'NG: {bad} / {n}'); sys.exit(bad > 0)
