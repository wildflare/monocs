#!/usr/bin/env python3
# Sixel の出る端末の代わり（BASIC の絵の試験用）。文字のますと絵の点を持ち、終わりの画面を PNG に書く
#   sixterm.py OUT.png COLSxROWS CELLWxCELLH[,nosixel] SECONDS PROG [ARG...]    標準入力の行を、画面が止まるたびに 1 行ずつ打つ
# 端末の決まり: 文字を書いたますの絵は消える。画面が上に送られると、絵も一緒に動く
import sys, os, pty, select, time, re, struct, fcntl, termios, codecs, unicodedata
import numpy as np

class Term:
    def __init__(s, cols, rows, cw, ch, sixel=True):
        s.cols, s.rows, s.cw, s.ch, s.sixel = cols, rows, cw, ch, sixel
        s.text = [[' '] * cols for _ in range(rows)]
        s.fg = [[7] * cols for _ in range(rows)]
        s.img = np.full((rows * ch, cols * cw), -1, np.int32)      # -1 は絵なし、ほかは 0xRRGGBB
        s.x = s.y = 0; s.pen = 7; s.save = (0, 0, 7); s.reply = b''; s.buf = ''; s.bytes = 0; s.images = 0
    def feed_line(s):
        if s.y < s.rows - 1: s.y += 1; return
        s.text = s.text[1:] + [[' '] * s.cols]; s.fg = s.fg[1:] + [[7] * s.cols]
        s.img[:-s.ch] = s.img[s.ch:].copy(); s.img[-s.ch:] = -1
    def putc(s, c):
        w = 2 if unicodedata.east_asian_width(c) in 'WF' else 1
        if s.x + w > s.cols: s.x = 0; s.feed_line()
        for k in range(w):
            s.text[s.y][s.x + k] = c if k == 0 else ''
            s.fg[s.y][s.x + k] = s.pen
            s.img[s.y * s.ch:(s.y + 1) * s.ch, (s.x + k) * s.cw:(s.x + k + 1) * s.cw] = -1
        s.x += w
    def feed(s, data):
        s.bytes += len(data.encode()); s.buf += data
        while s.buf:
            b = s.buf
            if b[0] != '\x1b':
                c = b[0]; s.buf = b[1:]
                if c == '\n': s.feed_line()
                elif c == '\r': s.x = 0
                elif c == '\b': s.x = max(0, s.x - 1)
                elif c >= ' ': s.putc(c)
                continue
            if len(b) < 2: return
            if b[1] == 'P':
                e = b.find('\x1b\\')
                if e < 0: return
                s.do_sixel(b[2:e]); s.buf = b[e + 2:]
            elif b[1] == '[':
                m = re.match(r'\x1b\[([?>=]?)([0-9;:]*)[ -/]*([@-~])', b)
                if not m: return
                s.buf = b[m.end():]; s.csi(*m.groups())
            else:
                if b[1] == '7': s.save = (s.x, s.y, s.pen)
                if b[1] == '8': s.x, s.y, s.pen = s.save
                s.buf = b[2:]
    def csi(s, pre, arg, f):
        a = [int(v or 0) for v in arg.split(';')] if arg else []
        if pre: return
        if f == 'H': s.y = min((a[0] if a else 1) or 1, s.rows) - 1; s.x = min((a[1] if len(a) > 1 else 1) or 1, s.cols) - 1
        elif f == 'G': s.x = min(a[0] if a else 1, s.cols) - 1
        elif f == 'J' and a == [2]:
            s.text = [[' '] * s.cols for _ in range(s.rows)]; s.img[:] = -1
        elif f == 'K':
            for x in range(s.x, s.cols): s.text[s.y][x] = ' '
        elif f == 'A': s.y = max(0, s.y - (a or [1])[0])
        elif f == 'C': s.x = min(s.cols - 1, s.x + (a or [1])[0])
        elif f == 'm':
            for v in a or [0]:
                if v in (0, 39): s.pen = 7
                elif 90 <= v < 98: s.pen = v - 90
        elif f == 'n' and a == [6]: s.reply += b'\x1b[%d;%dR' % (s.y + 1, s.x + 1)
        elif f == 'c': s.reply += b'\x1b[?61;4;6;22c' if s.sixel else b'\x1b[?61;6;22c'
        elif f == 't' and a == [16] and s.sixel: s.reply += b'\x1b[6;%d;%dt' % (s.ch, s.cw)
    def do_sixel(s, d):
        s.images += 1
        p, body = d.split('q', 1)
        m = re.match(r'"(\d+);(\d+);(\d+);(\d+)', body); tall = int(m[1]); w, h = int(m[3]), int(m[4]); body = body[m.end():]
        x0, y0 = s.x * s.cw, s.y * s.ch
        assert x0 + w <= s.cols * s.cw and y0 + h <= s.rows * s.ch, '絵が画面からはみ出した'
        pal, col, x, y = {}, 0, 0, 0; room = s.rows * s.ch - y0       # 縦 6 点の帯が収まらないと、端末は画面を送る
        assert room >= 6, '絵の帯で画面が送られる'
        for m in re.finditer(r'#(\d+)((?:;\d+)*)|!(\d+)([?-~])|([?-~])|([$-])', body):
            if m[1]:
                col = int(m[1])
                if m[2]:
                    v = [int(q) for q in m[2][1:].split(';')]; pal[col] = sum(v[1 + i] * 255 // 100 << (16 - 8 * i) for i in range(3))
            elif m[6]:
                x, y = 0, y + (6 * tall if m[6] == '-' else 0)
                assert y + 6 * tall <= room, '絵の帯で画面が送られる'
            else:
                n, bits = (int(m[3]), ord(m[4]) - 63) if m[3] else (1, ord(m[5]) - 63)
                assert x + n <= w
                for r in range(6 * tall):              # 縦の引き伸ばし（Windows Terminal と同じく、整数倍）
                    if bits >> r // tall & 1:
                        assert y + r < h; s.img[y0 + y + r, x0 + x:x0 + x + n] = pal[col]
                x += n
    def png(s, path):
        from PIL import Image, ImageDraw, ImageFont
        a = np.where(s.img < 0, 0, s.img)
        im = Image.fromarray(np.stack([a >> 16 & 255, a >> 8 & 255, a & 255], 2).astype(np.uint8)); d = ImageDraw.Draw(im)
        try: f = ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf', s.ch * 3 // 4)
        except OSError: f = ImageFont.load_default()
        for y in range(s.rows):
            for x in range(s.cols):
                u = ord(s.text[y][x] or ' ')
                if 0x2800 <= u < 0x2900:            # 点字は自分で描く
                    c = tuple(255 if s.fg[y][x] >> i & 1 else 0 for i in range(3))
                    for i, (px, py) in enumerate([(0, 0), (0, 1), (0, 2), (1, 0), (1, 1), (1, 2), (0, 3), (1, 3)]):
                        if u >> i & 1: d.ellipse([x * s.cw + px * s.cw // 2 + 1, y * s.ch + py * s.ch // 4 + 1, x * s.cw + px * s.cw // 2 + s.cw // 3, y * s.ch + py * s.ch // 4 + s.ch // 6], fill=c)
                elif u != 32:
                    k = s.fg[y][x]; d.text((x * s.cw, y * s.ch), s.text[y][x], font=f, fill=tuple(255 if k >> i & 1 else 0 for i in range(3)) if k else (128,) * 3)
        im.save(path)

def run(argv, size, cell, seconds, lines, sixel=True, env={}):
    t = Term(*size, *cell, sixel); pid, fd = pty.fork()
    if pid == 0:
        os.environ.update(env, TERM='xterm-256color'); time.sleep(0.2); os.execvp(argv[0], argv)
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack('HHHH', size[1], size[0], 0, 0))
    dec = codecs.getincrementaldecoder('utf-8')('replace'); end = time.time() + seconds; quiet = time.time()
    lines = list(lines)
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try: d = os.read(fd, 65536)
            except OSError: break
            if not d: break
            t.feed(dec.decode(d)); quiet = time.time()
            if t.reply: os.write(fd, t.reply); t.reply = b''
        elif lines and time.time() - quiet > 0.3:
            os.write(fd, lines.pop(0).encode()); quiet = time.time()
    try: os.kill(pid, 9)
    except OSError: pass
    os.waitpid(pid, 0)
    return t

if __name__ == '__main__':
    size = tuple(map(int, sys.argv[2].split('x'))); cell, *o = sys.argv[3].split(',')
    t = run(sys.argv[5:], size, tuple(map(int, cell.split('x'))), float(sys.argv[4]), [] if sys.stdin.isatty() else [l.rstrip('\n') + '\r' for l in sys.stdin], 'nosixel' not in o)
    t.png(sys.argv[1]); print(f'{t.bytes} bytes, {t.images} images')
