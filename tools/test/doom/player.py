# ゲーム（DOOM・Quake）を遊ぶ試験の、共通の部分: Sixel を出せてキーを離したことも届く端末のまねの中で、COMMAND を動かす
#   引数は OUTDIR [COLSxROWS] -- COMMAND...。環境変数: KEYUP=0 なら離したことの届かない端末、TALL=0 なら Sixel の縦の引き伸ばしを知らない端末、LAG=ミリ秒 なら絵の答えを遅らせる
import fcntl, os, pty, re, select, struct, sys, termios, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../basic"))
from sixterm import Term

out = sys.argv[1]; k = sys.argv.index("--"); cmd = sys.argv[k + 1:]
cols, rows = map(int, sys.argv[2].split("x")) if k > 2 else (120, 40)
CW, CH = 10, 20
keyup, lag = os.environ.get("KEYUP", "1") == "1", float(os.environ.get("LAG", "0")) / 1000
tall = os.environ.get("TALL", "1") == "1"
os.makedirs(out, exist_ok=True)
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm-256color"
    os.execvp(cmd[0], cmd)
def size(r):
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", r, cols, 0, 0))
size(rows)
stamps = []                     # 絵の届いた時刻
data = bytearray(); answers = []; seen = 0; alive = True; note_end = notes = 0
def pump(seconds, stop=None):
    global seen, alive, note_end, notes
    end = time.time() + seconds
    while alive and time.time() < end and not (stop and stop in data):
        while answers and answers[0][0] <= time.time():
            os.write(fd, answers.pop(0)[1])
        if not select.select([fd], [], [], 0.002 if answers else 0.02)[0]:
            continue
        try:
            d = os.read(fd, 1 << 18)
        except OSError:
            d = b""
        if not d:
            alive = False
            break
        data.extend(d)
        for m in re.finditer(rb"\x1b\[(5n|6n|[0-7];\d+;\d+,~|c|16t|\?1016\$p|\?9001\$p)", data[max(0, seen - 8):]):
            at = max(0, seen - 8) + m.end()
            if at <= seen:
                continue
            if m[1].endswith(b",~"):                # Windows Terminal は、鳴り終わるまで次の表示をしない
                note_end = max(note_end, time.time()) + int(m[1].split(b";")[1]) / 32; notes += 1
                continue
            a = {b"5n": b"\x1b[0n", b"6n": b"\x1b[%d;1R" % (1 + (240 if tall else 60) // CH), b"c": b"\x1b[?61;4;6;22c", b"16t": b"\x1b[6;%d;%dt" % (CH, CW), b"?1016$p": b"\x1b[?1016;0$y",
                 b"?9001$p": b"\x1b[?9001;%d$y" % (2 if keyup else 0)}[m[1]]
            if m[1] == b"5n":
                stamps.append(time.time())
            answers.append((max(note_end, time.time()) + (lag if m[1] == b"5n" else 0), a))
        seen = len(data)

VK = {"enter": (13, 13), "esc": (27, 27), "ctrl": (17, 0), "space": (32, 32), "up": (38, 0), "down": (40, 0), "left": (37, 0), "right": (39, 0)}
def key(name, down):
    vk, ch = VK.get(name) or (ord(name.upper()), ord(name))
    if keyup:
        os.write(fd, b"\x1b[%d;0;%d;%d;0;1_" % (vk, ch, down))
    elif down:
        os.write(fd, {"enter": b"\r", "esc": b"\x1b", "space": b" ", "up": b"\x1b[A", "down": b"\x1b[B", "left": b"\x1b[D", "right": b"\x1b[C", "ctrl": b"f"}.get(name) or name.encode())
def hold(names, seconds):
    end = time.time() + seconds
    for n in names: key(n, 1)
    while time.time() < end:
        pump(min(0.05, max(0, end - time.time())))
        if not keyup and time.time() < end:
            for n in names: key(n, 1)
    if keyup:
        for n in names: key(n, 0)
def tap(name, wait=0.4):
    key(name, 1); pump(0.08)
    if keyup: key(name, 0)
    pump(wait)

shots = []
def shot(name):                 # 大きさを変えると全部を描き直すので、その 1 枚だけを読めばよい
    global rows
    at = len(data); rows ^= 1; size(rows)
    end = time.time() + 5
    i = j = -1
    while alive and time.time() < end and j < 0:
        pump(0.05)
        i = data.find(b"\x1b[2J", at)
        j = data.find(b"\x1b[?2026l", i) if i >= 0 else -1
    if j < 0:
        print(name, "の絵が取れない")
    shots.append((name, rows, bytes(data[i:j]) if j >= 0 else b""))
def rate(name, a, t):
    d = bytes(data[a:]); s = time.time() - t
    print("%-6s %4.1f 枚/秒 %6.0f KB/秒 音 %d" % (name, d.count(b"\x1b[5n") / s, len(d) / s / 1000, len(re.findall(rb"\x1b\[[1-7];1;[1-9]\d*,~", d))))

def mouse(b, x, y, up=False): os.write(fd, b"\x1b[<%d;%d;%d%s" % (b, x, y, b"m" if up else b"M")); pump(0.03)

def finish():                   # Ctrl-C で終わらせて、撮った絵を OUTDIR/*.png に
    os.write(fd, b"\x03" if not keyup else b"\x1b[67;0;3;1;8;1_"); at = len(data)
    pump(3)
    print("終わり:", "ok" if not alive and b"\x1b[?1049l" in data[at:] else "NG", os.waitpid(pid, os.WNOHANG if alive else 0))
    for name, r, d in shots:
        s = Term(cols, r, CW, CH); s.feed(d.decode("latin-1"))
        s.png(f"{out}/{name}.png")
