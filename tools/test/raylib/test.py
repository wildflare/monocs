#!/usr/bin/env python3
# raylib の端末用の部分の試験。test.py DIR PART（DIR に same・random・input などの実行ファイル）
import re, subprocess, tempfile
from term import *

DIR, PART = os.path.abspath(sys.argv[1]), sys.argv[2]
bad = 0

def check(name, ok, more=''):
    global bad
    bad += not ok
    print(('ok    ' if ok else 'FAIL  ') + name, '' if ok else more)

def raw(path, w, h): return np.fromfile(path, np.uint8).reshape(h, w, 4)[:, :, :3]

def expected(a, size, cell, sixel):             # term_show の置き方・縮め方と同じ計算
    h, w = a.shape[:2]; cols, rows = size; cw, ch = cell
    s = min(1, cols * cw / w, (rows * ch - (6 if sixel else 0)) / h)
    tw, th = (cw, ch) if sixel else (1, 2)
    pw, ph = max(1, int(w * s * tw / cw + 0.001)), max(1, int(h * s * th / ch + 0.001))
    if (pw, ph) != (w, h):
        xs = [i * w // pw for i in range(pw + 1)]; ys = [i * h // ph for i in range(ph + 1)]
        t = np.add.reduceat(np.add.reduceat(a.astype(np.int64), ys[:-1], 0), xs[:-1], 1)
        a = (t // (np.diff(ys)[:, None, None] * np.diff(xs)[None, :, None])).astype(np.uint8)
    if not sixel: a = a.repeat(ch // 2, 0).repeat(cw, 1)
    o = np.zeros((rows * ch, cols * cw, 3), np.uint8)
    x, y = (cols - (pw + tw - 1) // tw) // 2 * cw, (rows - (ph + th - 1) // th) // 2 * ch
    o[y:y + a.shape[0], x:x + a.shape[1]] = a
    return o

def picture(seed, w, h, size=(80, 24), cell=(10, 20), sixel=True, photo=False, direct=False, delay=0, frames=60, limit=3, mean=None):
    with tempfile.TemporaryDirectory() as d:
        t = run([DIR + '/random', str(seed), str(frames), str(w), str(h)] + ['photo'] * photo + ['direct'] * direct, size, cell, 12, [(1.6 + frames / 60 + delay * 8 + (1.5 if photo else 0), b'\x1b')], sixel, delay=delay, cwd=d)
        if not w: w, h = size[0] * cell[0], size[1] * cell[1] - (6 if sixel else 0)
        diff = np.abs(expected(raw(d + '/last.raw', w, h), size, cell, sixel).astype(int) - t.shot)
    name = f'picture seed {seed} {w}x{h} on {size} {cell} {"sixel" if sixel else "blocks"}{" photo" if photo else ""}{" direct" if direct else ""}{" slow" if delay else ""}'
    ok = t.status == 0 and (diff.mean() < mean if mean else diff.max() <= limit)
    check(name, ok, f'status {t.status} max {diff.max()} mean {diff.mean():.2f} points {(diff.max(2) > limit).sum()}')

def keys(name, script, want, seconds=4, **o):
    with tempfile.TemporaryDirectory() as d:
        t = run([DIR + '/input'], script=script + [(seconds - 1, b'\x1b[21~')], seconds=seconds + 2, cwd=d, **o)
        got = [l for l in open(d + '/input.txt').read().split('\n') if l and l not in ('key 299',)]
    check(name, got == want and t.status == 0, f'status {t.status}\n   got  {got}\n   want {want}')

if PART == 'picture1':
    for s in range(1, 4): picture(s, 640, 400)
elif PART == 'picture4':
    picture(4, 640, 400, size=(64, 21), cell=(10, 20))                      # ちょうど入る
    picture(5, 333, 211, size=(100, 30), cell=(9, 17))
    picture(6, 0, 0, size=(70, 20), cell=(8, 16))                           # 画面いっぱい
    picture(7, 640, 400, delay=0.15)                                        # 描くのが遅い端末
elif PART == 'picture2':
    picture(11, 640, 400, sixel=False)
    picture(12, 300, 200, size=(90, 31), cell=(10, 20), sixel=False)
elif PART == 'picture3':
    picture(13, 800, 450, size=(60, 20), cell=(10, 20), mean=3.5)           # 縮める（色が増えるので、近ければよい）
    picture(14, 1280, 720, size=(80, 24), cell=(7, 15), mean=3.5)
    picture(15, 400, 300, photo=True, frames=5, mean=14)                    # 256 色を超える絵
elif PART == 'direct':                          # 消して直接描く（描いた所の印だけで、消す所・送る所を決めている）
    for s in range(21, 25): picture(s, 640, 400, direct=True, frames=90)
    picture(25, 640, 400, direct=True, sixel=False)
    picture(26, 1500, 300, direct=True, size=(90, 24), mean=3.5)
elif PART == 'input':
    U = lambda s: s.encode()
    keys('letters', [(1, b'a'), (1.4, b'B'), (1.8, b' ')],
         ['key 65', 'char 97', 'released 65', 'key 340', 'key 66', 'char 66', 'released 66', 'released 340', 'key 32', 'char 32', 'released 32'])
    keys('special keys', [(1, b'\x1b[A'), (1.3, b'\x1b[3~'), (1.6, b'\x1bOP'), (1.9, b'\r'), (2.2, b'\x7f'), (2.5, b'\x1b[24~')],
         [f'{w} {k}' for k in (265, 261, 290, 257, 259, 301) for w in ('key', 'released')])
    keys('ESC is a key', [(1, b'\x1b')], ['key 256', 'released 256'])
    keys('Japanese', [(1, U('あ𠮷'))], ['char 12354', 'char 134071'])
    keys('held key', [(1, b'\x1b[C'), (1.5, b'\x1b[C')] + [(1.5 + i * 0.033, b'\x1b[C') for i in range(1, 20)],
         ['key 262', 'released 262', 'key 262'] + ['repeat 262'] * 19 + ['released 262'])
    W = lambda vk, down, ch=0, mods=0: b'\x1b[%d;0;%d;%d;%d;1_' % (vk, ch, down, mods)     # 放したことも届く端末
    def keys_up(name, script, want): keys(name + ' (key releases reported)', script, want, key_up=True)
    keys_up('two keys at once', [(1, W(37, 1)), (1.5, W(37, 1) + W(32, 1, 32)), (1.8, W(37, 0)), (2.2, W(32, 0, 32))],
            ['key 263', 'key 32', 'char 32', 'repeat 263', 'released 263', 'released 32'])
    keys_up('a tap within one frame', [(1, W(65, 1, 97) + W(65, 0, 97))], ['key 65', 'char 97', 'released 65'])
    keys_up('shift as a key', [(1, W(16, 1, 0, 16)), (1.2, W(65, 1, 65, 16)), (1.4, W(65, 0, 65, 16)), (1.6, W(16, 0))],
            ['key 340', 'key 65', 'char 65', 'released 65', 'released 340'])
    keys_up('surrogates and symbols', [(1, W(0, 1, 0xD842) + W(0, 1, 0xDFB7)), (1.3, W(189, 1, 45)), (1.5, W(189, 0, 45)), (1.7, 'あ'.encode())],
            ['char 134071', 'key 45', 'char 45', 'released 45', 'char 12354'])
    keys('two quick taps', [(1, b'x'), (1.1, b'x')], ['key 88', 'char 120', 'char 120', 'released 88', 'key 88', 'released 88'])
    # 400×300 の絵は、80×24・10×20 の端末で (200, 80) から
    keys('mouse in dots', [(1, b'\x1b[<0;301;181M'), (1.3, b'\x1b[<0;311;181m'), (1.6, b'\x1b[<2;201;81M\x1b[<2;201;81m'), (2, b'\x1b[<64;250;100M'), (2.2, b'\x1b[<65;250;100M')],
         ['down 0 100,100', 'tap', 'up 0 110,100', 'down 1 0,0', 'tap', 'up 1 0,0', 'wheel 1', 'wheel -1'])
    keys('mouse in cells', [(1, b'\x1b[<0;31;10M'), (1.3, b'\x1b[<0;31;10m')], ['down 0 105,110', 'tap', 'up 0 105,110'], pixel_mouse=False)
    keys('resize', [(1, lambda t: t.resize(50, 20))], ['size 500x394'])
elif PART == 'ends':
    def end(name, script, status, argv=('random', '1', '9', '320', '200'), **o):
        with tempfile.TemporaryDirectory() as d: t = run([DIR + '/' + argv[0], *argv[1:]], script=script, seconds=6, cwd=d, **o)
        left = [m for m, v in t.modes.items() if v and m not in (25,)]
        check(name, t.status == status and not left and t.modes.get(25), f'status {t.status} modes {t.modes}')
    end('ESC ends', [(1, b'\x1b')], 0)
    end('Ctrl-C ends', [(1, b'\x03')], 0)
    end('Ctrl-C twice', [(1, b'\x03\x03')], 130)
    end('SIGTERM', [(1, lambda t: subprocess.run(['pkill', '-TERM', '-f', DIR + '/random 1 9 320 200']))], -15)
    end('a slow terminal', [(1, b'\x1b')], 0, delay=0.4)
    r = subprocess.run([DIR + '/random', '1', '1', '99', '99'], stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=5)
    check('not a terminal', 'run this in a terminal' in r.stderr and not r.stdout, r)
if PART == 'hw':                                # 実機: ssh の先で描いた絵が、端末に正しく出ているか
    host = os.environ.get('NOS_HOST', '192.168.7.2')
    ssh = ['ssh', '-t', '-q', '-o', 'BatchMode=yes', '-i', os.path.expanduser('~/.ssh/id_ecdsa_monocs'), 'monocs@' + host]
    for seed, mode in (1, 'sixel'), (2, 'blocks'):
        t = run(ssh + [f'cd /tmp/raytest; run -lraylib random.c {seed} 90 640 400'], sixel=mode == 'sixel', seconds=14, script=[(8, b'\x1b')])
        subprocess.run(['curl', '-s', '-o', '/tmp/raylib-last.raw', f'http://{host}/tmp/raytest/last.raw'])
        diff = np.abs(expected(raw('/tmp/raylib-last.raw', 640, 400), (80, 24), (10, 20), mode == 'sixel').astype(int) - t.shot)
        left = [m for m, v in t.modes.items() if v and m != 25]
        check(f'{mode} over ssh, {t.frames} frames', t.status == 0 and diff.max() <= 3 and not left, f'status {t.status} max {diff.max()} modes {left}')
sys.exit(bad > 0)
