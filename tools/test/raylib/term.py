# raylib の試験用の端末の代わり: BASIC の試験のもの（sixterm.py）に、描き終えた答え・マウス・▀ の色を足す
import re, os, pty, select, time, struct, fcntl, termios, codecs, signal, sys
sys.path.insert(0, os.path.dirname(__file__) + '/../basic')
import sixterm
import numpy as np

class Term(sixterm.Term):
    def __init__(s, cols, rows, cw, ch, sixel=True, pixel_mouse=True, key_up=False):
        super().__init__(cols, rows, cw, ch, sixel)
        s.fgc = s.bgc = 0; s.modes = {}; s.done = []; s.pixel_mouse = pixel_mouse; s.key_up = key_up; s.frames = 0; s.times = []
    def csi(s, pre, arg, f):
        if pre == '?' and f in 'hl':
            for m in arg.split(';'): s.modes[int(m)] = f == 'h'
            if arg == '1049': s.img[:] = -1
            return
        a = [int(v or 0) for v in arg.split(';')] if arg else []
        if f == 'n' and a == [5]: s.frames += 1; s.times.append(time.time()); s.done.append(time.time()); return
        if f == 'm' and len(a) == 5 and a[0] in (38, 48):
            c = a[2] << 16 | a[3] << 8 | a[4]
            if a[0] == 38: s.fgc = c
            else: s.bgc = c
            return
        super().csi(pre, arg, f)
    def feed(s, data):
        for mode in re.findall(r'\x1b\[\?(\d+)\$p', data):    # 使える印（DECRQM）の問い合わせ
            ok = {'1016': s.pixel_mouse, '9001': s.key_up}[mode]
            s.reply += b'\x1b[?%s;%d$y' % (mode.encode(), 2 if ok else 0)
        data = re.sub(r'\x1b\[\?\d+\$p', '', data)
        super().feed(data)
    def putc(s, c):
        x, y = s.x, s.y
        super().putc(c)
        if c == '▀':
            h = s.ch // 2
            s.img[y * s.ch:y * s.ch + h, x * s.cw:(x + 1) * s.cw] = s.fgc
            s.img[y * s.ch + h:(y + 1) * s.ch, x * s.cw:(x + 1) * s.cw] = s.bgc
    def rgb(s):
        a = np.where(s.img < 0, 0, s.img)
        return np.stack([a >> 16 & 255, a >> 8 & 255, a & 255], 2).astype(np.uint8)

# argv を動かし、script の (秒, バイト列か関数) を順に送る。delay: 描き終えた答えの遅れ
def run(argv, size=(80, 24), cell=(10, 20), seconds=3, script=(), sixel=True, env={}, delay=0, cwd=None, pixel_mouse=True, key_up=False):
    t = Term(*size, *cell, sixel, pixel_mouse, key_up)
    pid, fd = pty.fork()
    if pid == 0:
        if cwd: os.chdir(cwd)
        os.environ.update(env, TERM='xterm-256color')
        os.execvp(argv[0], argv)
    setsize = lambda w, h: fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack('HHHH', h, w, 0, 0))
    setsize(*size); t.resize = setsize
    dec = codecs.getincrementaldecoder('utf-8')('replace'); start = time.time(); script = list(script); t.shot = None; t.status = None
    while time.time() - start < seconds:
        now = time.time()
        while script and now - start >= script[0][0]:
            act = script.pop(0)[1]
            if callable(act): act(t)
            else: os.write(fd, act)
        while t.done and now >= t.done[0] + delay: t.done.pop(0); os.write(fd, b'\x1b[0n')
        if select.select([fd], [], [], 0.005)[0]:
            try: d = os.read(fd, 65536)
            except OSError: break
            if not d: break
            if '\x1b[?1049l' in dec.decode(b'') + d.decode('utf-8', 'ignore') and t.shot is None: t.shot = t.rgb()
            t.feed(dec.decode(d))
            if t.reply: os.write(fd, t.reply); t.reply = b''
    for _ in range(100):
        p, st = os.waitpid(pid, os.WNOHANG)
        if p: t.status = os.waitstatus_to_exitcode(st); break
        time.sleep(0.01)
    else:
        os.kill(pid, signal.SIGKILL); os.waitpid(pid, 0)
    os.close(fd)
    if t.shot is None: t.shot = t.rgb()
    return t

def save(a, path):
    from PIL import Image
    Image.fromarray(a).save(path)
