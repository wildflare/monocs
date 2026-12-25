#!/usr/bin/env python3
# mdv の試験に使う端末の代わり: 色・飾り・画面の一部の送り・Sixel を持ち、画面を PNG に書ける（python3 の numpy、PNG には Pillow）
#   screen.py OUT.png COLSxROWS [-e NAME=VALUE]… KEYS PROG [ARG…]     KEYS は Python の文字列の書き方（"\t\r" など。1 つずつ打つ）
# 端末の決まり（Windows Terminal と同じ）: 文字を書いた・消したますの絵は消える。送ると絵も一緒に動く。
# Sixel の帯（縦 6 点）が画面の下に収まらないと、画面が送られる → ここでは誤りにする
import sys, os, pty, select, time, re, struct, fcntl, termios, codecs, unicodedata, signal
import numpy as np

BASE = [0x0c0c0c, 0xc50f1f, 0x13a10e, 0xc19c00, 0x0037da, 0x881798, 0x3a96dd, 0xcccccc, 0x767676, 0xe74856, 0x16c60c, 0xf9f1a5, 0x3b78ff, 0xb4009e, 0x61d6d6, 0xf2f2f2]
def color256(n):
    if n < 16: return BASE[n]
    if n > 231: return (8 + (n - 232) * 10) * 0x10101
    r, g, b = [(0 if v == 0 else 55 + v * 40) for v in ((n - 16) // 36, (n - 16) // 6 % 6, (n - 16) % 6)]
    return r << 16 | g << 8 | b
PLAIN = (None, None, frozenset())       # 文字の色、地の色、飾り

class Term:
    def __init__(s, cols, rows, cw=10, ch=20, sixel=True, dh=True):     # dh: 2 倍の文字の行（ESC # 3・4・6）を知っている
        s.dh, s.size = dh, [5] * rows
        s.cols, s.rows, s.cw, s.ch, s.sixel = cols, rows, cw, ch, sixel
        s.cell = [[(' ', PLAIN)] * cols for _ in range(rows)]
        s.img = np.full((rows * ch, cols * cw), -1, np.int32)
        s.x = s.y = 0; s.pen = PLAIN; s.save = (0, 0, PLAIN); s.top, s.bottom = 0, rows
        s.reply = b''; s.buf = ''; s.bytes = s.images = s.frames = 0; s.links = []; s.alt = False; s.cursor = True
    def scroll(s, n):                   # 送る範囲の中を、上へ n 行（負なら下へ）
        a, b, blank = s.top, s.bottom, [(' ', PLAIN)] * s.cols; h = b - a; n = max(-h, min(h, n))
        part, im = s.cell[a:b], s.img[a * s.ch:b * s.ch].copy(); new = np.full_like(im, -1); k = abs(n) * s.ch
        if n > 0: part = part[n:] + [blank[:] for _ in range(n)]; new[:h * s.ch - k] = im[k:]
        if n < 0: part = [blank[:] for _ in range(-n)] + part[:n]; new[k:] = im[:h * s.ch - k]
        z = s.size[a:b]; s.size[a:b] = z[n:] + [5] * n if n > 0 else [5] * -n + z[:h + n]
        if n: s.cell[a:b] = part; s.img[a * s.ch:b * s.ch] = new
    def width(s): return s.cols if s.size[s.y] == 5 else s.cols // 2
    def line_size(s, n):
        if not s.dh or n == s.size[s.y]: return
        s.size[s.y] = n; s.img[s.y * s.ch:(s.y + 1) * s.ch] = -1
        if n != 5: s.erase(s.y, s.cols // 2, s.cols); s.x = min(s.x, s.width() - 1)
    def feed_line(s):
        if s.y == s.bottom - 1: s.scroll(1)
        elif s.y < s.rows - 1: s.y += 1
    def erase(s, y, x0, x1):
        for x in range(x0, x1): s.cell[y][x] = (' ', (None, s.pen[1], frozenset()))
        s.img[y * s.ch:(y + 1) * s.ch, x0 * s.cw:x1 * s.cw] = -1
    def putc(s, c):
        w = 0 if unicodedata.combining(c) else 2 if unicodedata.east_asian_width(c) in 'WF' else 1
        if not w: return
        if s.x + w > s.width(): s.x = 0; s.feed_line()
        s.erase(s.y, s.x, s.x + w)
        for k in range(w): s.cell[s.y][s.x + k] = (c if k == 0 else '', s.pen)
        s.x += w
    def feed(s, data):
        s.bytes += len(data.encode()); s.buf += data
        while s.buf:
            b = s.buf
            if b[0] != '\x1b':
                c = b[0]; s.buf = b[1:]
                if c == '\n': s.feed_line(); s.x = 0      # 端末の ONLCR の分も（raw でも OPOST は残る）
                elif c == '\r': s.x = 0
                elif c == '\b': s.x = max(0, s.x - 1)
                elif c >= ' ': s.putc(c)
                continue
            if len(b) < 2: return
            if b[1] in 'P]':
                e = b.find('\x1b\\')
                if e < 0: return
                if b[1] == 'P': s.do_sixel(b[2:e])
                elif b.startswith('\x1b]8;;') and e > 5: s.links.append(b[5:e])
                s.buf = b[e + 2:]
            elif b[1] == '[':
                m = re.match(r'\x1b\[([?>=]?)([0-9;:]*)([@-~])', b)
                if not m:
                    assert len(b) < 40, 'わからない命令: %r' % b[:40]
                    return
                s.buf = b[m.end():]; s.csi(*m.groups())
            elif b[1] == '#':
                if len(b) < 3: return
                assert b[2] in '3456'; s.line_size(int(b[2])); s.buf = b[3:]
            else:
                assert b[1] in '78', 'わからない命令: %r' % b[:10]
                if b[1] == '7': s.save = (s.x, s.y, s.pen)
                else: s.x, s.y, s.pen = s.save
                s.buf = b[2:]
    def csi(s, pre, arg, f):
        a = [int(v or 0) for v in arg.split(';')] if arg else []; n = (a or [1])[0] or 1
        if pre == '?':
            if a == [2026] and f == 'l': s.frames += 1
            if a == [1049]: s.alt = f == 'h'
            if a == [25]: s.cursor = f == 'h'
            return
        if f == 'H': s.y = min(n, s.rows) - 1; s.x = min((a[1] if len(a) > 1 else 1) or 1, s.width()) - 1
        elif f == 'J' and a == [2]:
            s.size = [5] * s.rows
            for y in range(s.rows): s.erase(y, 0, s.cols)
        elif f == 'K' and not a: s.erase(s.y, min(s.x, s.cols), s.cols)
        elif f == 'A': s.y = max(0, s.y - n)
        elif f == 'B': s.y = min(s.rows - 1, s.y + n)
        elif f == 'C': s.x = min(s.width() - 1, s.x + n)
        elif f == 'S': s.scroll(n)
        elif f == 'T': s.scroll(-n)
        elif f == 'r':
            s.top, s.bottom = ((a[0] or 1) - 1, a[1]) if len(a) > 1 else (0, s.rows); s.x = s.y = 0
        elif f == 'm': s.sgr(a or [0])
        elif f == 'n' and a == [6]: s.reply += b'\x1b[%d;%dR' % (s.y + 1, s.x + 1)
        elif f == 'c': s.reply += b'\x1b[?61;4;6;22c' if s.sixel else b'\x1b[?61;6;22c'
        elif f == 't' and a == [16]: s.reply += b'\x1b[6;%d;%dt' % (s.ch, s.cw)
        else: assert False, 'わからない命令: CSI %s %s' % (arg, f)
    def sgr(s, a):
        fg, bg, deco = s.pen; i = 0
        while i < len(a):
            v = a[i]; i += 1
            if v == 0: fg, bg, deco = PLAIN
            elif v in (1, 3, 4, 7, 9): deco = deco | {v}
            elif v == 49: bg = None
            elif v in (38, 48):
                if a[i] == 5: c = color256(a[i + 1]); i += 2
                else: c = a[i + 1] << 16 | a[i + 2] << 8 | a[i + 3]; i += 4
                if v == 38: fg = c
                else: bg = c
            else: assert False, 'わからない色: %d' % v
        s.pen = (fg, bg, deco)
    def do_sixel(s, d):
        s.images += 1
        p, body = d.split('q', 1)
        m = re.match(r'"(\d+);(\d+);(\d+);(\d+)', body); w, h = int(m[3]), int(m[4]); body = body[m.end():]
        x0, y0 = s.x * s.cw, s.y * s.ch; room = s.bottom * s.ch - y0
        assert x0 + w <= s.cols * s.cw and h <= room, '絵が画面からはみ出した'
        assert room >= 6, '絵の帯で画面が送られる'
        pal, col, x, y = {}, 0, 0, 0
        for m in re.finditer(r'#(\d+)((?:;\d+)*)|!(\d+)([?-~])|([?-~])|([$-])', body):
            if m[1]:
                col = int(m[1]); assert col < 256
                if m[2]:
                    v = [int(q) for q in m[2][1:].split(';')]; assert max(v[1:]) <= 100
                    pal[col] = sum((v[1 + i] * 255 + 50) // 100 << (16 - 8 * i) for i in range(3))
            elif m[6]:
                x, y = 0, y + (6 if m[6] == '-' else 0)
                assert y + 6 <= room, '絵の帯で画面が送られる'
            else:
                n, bits = (int(m[3]), ord(m[4]) - 63) if m[3] else (1, ord(m[5]) - 63)
                assert x + n <= w
                for r in range(6):
                    if bits >> r & 1:
                        assert y + r < h; s.img[y0 + y + r, x0 + x:x0 + x + n] = pal[col]
                x += n
    def lines(s): return [''.join(c for c, _ in r).rstrip() for r in s.cell]
    def png(s, path, scale=1):
        from PIL import Image, ImageDraw, ImageFont
        def font(p):
            try: return ImageFont.truetype(p, s.ch * 3 // 4)
            except OSError: return ImageFont.load_default()
        latin = [font('/usr/share/fonts/truetype/dejavu/DejaVuSansMono%s.ttf' % b) for b in ('', '-Bold')]
        cjk = [font('/usr/share/fonts/opentype/noto/NotoSansCJK-%s.ttc' % b) for b in ('Regular', 'Bold')]
        im = Image.new('RGB', (s.cols * s.cw, s.rows * s.ch), (12, 12, 12)); d = ImageDraw.Draw(im); rgb = lambda c: (c >> 16, c >> 8 & 255, c & 255)
        for y, row in enumerate(s.cell):
            for x, (c, (fg, bg, deco)) in enumerate(row):
                f, b = 0xcccccc if fg is None else fg, 0x0c0c0c if bg is None else bg
                if 7 in deco: f, b = b, f
                X, Y = x * s.cw, y * s.ch
                if b != 0x0c0c0c: d.rectangle([X, Y, X + s.cw - 1, Y + s.ch - 1], fill=rgb(b))
                if c.strip():
                    wide = unicodedata.east_asian_width(c) in 'WF'; bold = 1 in deco
                    if c in '─━│┼┿': k = 2 if c in '━┿' else 1; c in '─━┼┿' and d.rectangle([X, Y + 10, X + s.cw - 1, Y + 9 + k], fill=rgb(f)); c in '│┼┿' and d.rectangle([X + 5, Y, X + 5, Y + s.ch - 1], fill=rgb(f))
                    elif c == '▌': d.rectangle([X, Y, X + s.cw // 2 - 1, Y + s.ch - 1], fill=rgb(f))
                    elif c == '▀': d.rectangle([X, Y, X + s.cw - 1, Y + s.ch // 2 - 1], fill=rgb(f))
                    elif wide: d.text((X + 2, Y - 2), c, font=cjk[bold], fill=rgb(f))
                    else: d.text((X, Y + 1), c, font=latin[bold], fill=rgb(f))
                if 4 in deco and c != '': d.line([X, Y + s.ch - 2, X + s.cw * (2 if c.strip() and unicodedata.east_asian_width(c) in 'WF' else 1) - 1, Y + s.ch - 2], fill=rgb(f))
        for y, z in enumerate(s.size):
            if z == 5: continue
            half = im.crop((0, y * s.ch, s.cols // 2 * s.cw, (y + 1) * s.ch)).resize((s.cols // 2 * s.cw * 2, s.ch * 2), Image.BICUBIC)
            im.paste(half.crop((0, s.ch if z == 4 else 0, half.width, s.ch * (2 if z == 4 else 1))), (0, y * s.ch))
        a = np.array(im); on = s.img >= 0
        for i in range(3): a[..., i][on] = s.img[on] >> (16 - 8 * i) & 255
        im = Image.fromarray(a)
        if scale != 1: im = im.resize((int(im.width * scale), int(im.height * scale)), Image.LANCZOS)
        im.save(path)

class Run:
    """プログラムを端末の代わりの中で動かす。key() は 1 つ打って、描き終わる（?2026l が届く）まで待つ"""
    def __init__(s, argv, cols, rows, sixel=True, env={}, wait=20, dh=True):
        s.t = Term(cols, rows, sixel=sixel, dh=dh); s.dec = codecs.getincrementaldecoder('utf-8')('replace'); s.code = None; s.wait = wait
        s.pid, s.fd = pty.fork()
        if s.pid == 0:
            signal.signal(signal.SIGWINCH, signal.SIG_IGN); time.sleep(0.05); signal.signal(signal.SIGWINCH, signal.SIG_DFL)
            os.environ.update(env, TERM='xterm-256color'); os.execvp(argv[0], argv)
        s.size(cols, rows)
    def size(s, cols, rows): fcntl.ioctl(s.fd, termios.TIOCSWINSZ, struct.pack('HHHH', rows, cols, 0, 0))
    def pump(s, until):
        end = time.time() + s.wait
        while not until():
            left = end - time.time()
            assert left > 0, '答えない'
            if not select.select([s.fd], [], [], left)[0]: continue
            try: d = os.read(s.fd, 65536)
            except OSError: d = b''
            if not d: s.code = os.waitstatus_to_exitcode(os.waitpid(s.pid, 0)[1]); return
            s.t.feed(s.dec.decode(d))
            if s.t.reply: os.write(s.fd, s.t.reply); s.t.reply = b''
    def start(s): s.pump(lambda: s.t.frames > 0); return s.t
    def key(s, k):
        n = s.t.frames; os.write(s.fd, k.encode()); s.pump(lambda: s.t.frames > n); return s.t
    def resize(s, cols, rows):
        old, s.t = s.t, Term(cols, rows, sixel=s.t.sixel, dh=s.t.dh); s.t.alt = old.alt; s.size(cols, rows); s.pump(lambda: s.t.frames > 0); return s.t
    def quit(s): os.write(s.fd, b'q'); s.pump(lambda: False); return s.code
    def kill(s):
        try: os.kill(s.pid, 9); os.waitpid(s.pid, 0)
        except (OSError, ChildProcessError): pass

if __name__ == '__main__':
    a = sys.argv[1:]; path = a.pop(0); c, r = map(int, a.pop(0).split('x')); env = {}
    while a[0] == '-e': k, v = a[1].split('=', 1); env[k] = v; a = a[2:]
    keys = a.pop(0).encode().decode('unicode_escape'); run = Run(a, c, r, env=env); t = run.start()
    for k in re.findall(r'\x1b\[[0-9;]*[A-Za-z~]|/[^\r]*\r|.', keys, re.S):
        if k[0] == '/' and len(k) > 1:
            os.write(run.fd, k[:-1].encode()); time.sleep(0.2); k = k[-1]
        t = run.key(k)
    t.png(path); run.kill()
