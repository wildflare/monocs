#!/usr/bin/env python3
# mdv の画面の試験: 乱数で作った文書を、乱数のキーで動かし、
#   - 1 つ打つたびの画面（端末に送ってもらい、出てきた行だけを描いたもの）が、Ctrl-L で全部を描き直したものと同じか
#   - 窓の大きさを変えても落ちず、見えている場所がずれないか、終わりに端末を元に戻すか
#   view_test.py MDV [数 [種]]
import sys, os, random, tempfile, concurrent.futures as cf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, screen

def png(path, r):
    from PIL import Image
    w, h = r.randint(1, 900), r.randint(1, 700); y, x = np.mgrid[0:h, 0:w]
    a = np.stack([x * 255 // w, y * 255 // h, (x ^ y) & 255], 2).astype(np.uint8) if r.random() < .6 else np.full((h, w, 3), r.randrange(256), np.uint8)
    im = Image.fromarray(a)
    if r.random() < .3: im.putalpha(r.randrange(256))
    im.save(path)

WORDS = ['日本語', '長い文章', 'word', 'hello', '、', '。', '「括弧」', 'a', 'とても', '**太字**', '*it*', '`code x`', '[リンク](b.md)', '[見出し](#見出し-1)', '<br>', '&amp;', 'https://example.com/x', '![絵](p0.png)', '![x](none.png)', '~~del~~', 'x' * 45, '\n', '\\*', '🎉', 'é']
def words(r, n): return ' '.join(r.choice(WORDS) for _ in range(r.randint(1, n)))
def one_line(r, n): return words(r, n).replace('\n', ' ')
def document(r):
    s = []
    for _ in range(r.randint(3, 45)):
        k = r.randrange(11)
        if k == 0: s.append('#' * r.randint(1, 6) + ' ' + r.choice(['見出し 1', '見出し', 'Title & `x`', one_line(r, 3)]))
        elif k == 1: s.append('\n'.join('  ' * r.randint(0, 2) + r.choice(['- ', '1. ', '- [x] ']) + one_line(r, 12) for _ in range(r.randint(1, 6))))
        elif k == 2: s.append('```\n' + '\n'.join(r.choice(['', '\tint x;', 'y' * r.randint(1, 200), '日本' * 50]) for _ in range(r.randint(0, 6))) + '\n```')
        elif k == 3:
            n = r.randint(1, 6); s.append('\n'.join('|' + '|'.join(one_line(r, 6) if i != 1 else r.choice(['---', ':-:', '--:']) for _ in range(n)) + '|' for i in range(r.randint(2, 6))))
        elif k == 4: s.append('> ' + words(r, 20).replace('\n', '\n> '))
        elif k == 5: s.append('![p](p%d.png)' % r.randrange(3))
        elif k == 6: s.append(r.choice(['---', '<!-- x\ny -->', '<p>html <b>x</b> <img src="p1.png"></p>', '> - ![q](p2.png)\n>\n> 1. x']))
        else: s.append(words(r, 60))
    return '\n\n'.join(s) + '\n'

KEYS = ['j'] * 6 + ['k'] * 4 + [' ', 'b', 'd', 'u', 'g', 'G', '\t', '\t', '\t', '\x1b[Z', '\r', '\r', '\x7f', '\x7f', 't', 'h', 'n', 'N', 'r', '\x1b[B', '\x1b[A', '\x1b[6~', '\x1b[5~', '\x1b[H', '\x1b[F', 'size', 'find']
def one(mdv, seed):
    r = random.Random(seed); log = []; bigs = set()
    with tempfile.TemporaryDirectory() as d:
        for i in range(3): png(f'{d}/p{i}.png', r)
        for f in 'ab': open(f'{d}/{f}.md', 'w').write(document(r))
        run = screen.Run([mdv, f'{d}/a.md'], r.randint(20, 140), r.randint(4, 45), sixel=r.random() < .7, dh=r.random() < .7)
        try:
            run.start(); assert run.t.alt and not run.t.cursor
            for _ in range(60):
                k = r.choice(KEYS); log.append(k)
                if k == 'size': run.resize(run.t.cols + r.choice([-1, 1]) if r.random() < .2 and 30 < run.t.cols < 130 else (run.t.cols + r.randint(1, 60)) % 121 + 20, r.randint(4, 45))
                elif k == 'find': os.write(run.fd, r.choice('/?').encode() + r.choice(['日本', 'HELLO', 'hello', 'x', '章 word', 'zz', '']).encode()); run.key('\r')
                else: run.key(k)
                a = (run.t.lines()[:-1], [[c for c in q] for q in run.t.cell[:-1]], run.t.img.copy(), run.t.size[:])
                run.key('\x0c'); b = (run.t.lines()[:-1], run.t.cell[:-1], run.t.img, run.t.size)
                assert a[0] == b[0], '文字が違う'
                assert a[1] == b[1], '色が違う'
                assert a[3] == b[3] and (run.t.dh or set(b[3]) == {5}) and b[3][-1] == 5, '行の大きさが違う'
                for y, z in enumerate(b[3][:-2]): assert z != 3 or b[3][y + 1] == 4 and b[0][y] == b[0][y + 1], '2 倍の行の下半分がない'
                bigs.update(b[3])
                assert np.array_equal(a[2], b[2]), '絵が違う'
            assert run.quit() == 0 and not run.t.alt and run.t.cursor, '終わり方'
        except AssertionError as e: return seed, str(e) or 'assert', log, run.t.lines()
        finally: run.kill()
    return seed, None, log, bigs

if __name__ == '__main__':
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 40; first = int(sys.argv[3]) if len(sys.argv) > 3 else 1; bad = 0; seen = set()
    with cf.ProcessPoolExecutor(4) as ex:
        for seed, e, log, lines in ex.map(one, [sys.argv[1]] * n, range(first, first + n)):
            if not e: seen |= lines
            if e:
                bad += 1
                if bad <= 2: print('NG: 種', seed, e, log[-6:]); print('\n'.join(lines or []))
    if n >= 20 and not {3, 4} <= seen: bad += 1; print('NG: 2 倍の行が一度も出ていない')
    print(f'ok: mdv の画面 {n} 通り' if not bad else f'NG: {bad} / {n}'); sys.exit(bad > 0)
