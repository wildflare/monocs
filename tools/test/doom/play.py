#!/usr/bin/env python3
# DOOM（tools/port/doom.sh）を、Sixel を出せてキーを離したことも届く端末のまねの中で遊んでみる:
#   python3 tools/test/doom/play.py OUTDIR [COLSxROWS] -- COMMAND...     例: -- ssh -t root@192.168.7.2 doom
# 新しいゲームを始め、歩き、撃ち、扉の前で「使う」を押し、終わる。その間の絵を OUTDIR/*.png に。1 秒ごとの絵の数・送る量・
# 音の数を出す。環境変数: KEYUP=0 なら離したことの届かない端末、LAG=ミリ秒 なら絵の答えを遅らせる
import fcntl, os, pty, re, select, struct, sys, termios, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../basic"))
from sixterm import Term

out = sys.argv[1]; k = sys.argv.index("--"); cmd = sys.argv[k + 1:]
cols, rows = map(int, sys.argv[2].split("x")) if k > 2 else (120, 40)
CW, CH = 10, 20
keyup, lag = os.environ.get("KEYUP", "1") == "1", float(os.environ.get("LAG", "0")) / 1000
os.makedirs(out, exist_ok=True)
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm-256color"
    os.execvp(cmd[0], cmd)
def size(r):
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", r, cols, 0, 0))
size(rows)
data = bytearray(); answers = []; seen = 0; alive = True
def pump(seconds, stop=None):
    global seen, alive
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
        for m in re.finditer(rb"\x1b\[(5n|c|16t|\?1016\$p|\?9001\$p)", data[max(0, seen - 8):]):
            at = max(0, seen - 8) + m.end()
            if at <= seen:
                continue
            a = {b"5n": b"\x1b[0n", b"c": b"\x1b[?61;4;6;22c", b"16t": b"\x1b[6;%d;%dt" % (CH, CW), b"?1016$p": b"\x1b[?1016;0$y",
                 b"?9001$p": b"\x1b[?9001;%d$y" % (2 if keyup else 0)}[m[1]]
            answers.append((time.time() + (lag if m[1] == b"5n" else 0), a))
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

pump(60, b"\x1b[5n"); t0 = time.time()
if not alive:
    print(data.decode(errors="replace")[-2000:]); sys.exit(1)
pump(1.5); shot("title")
tap("esc"); shot("menu")
for _ in range(3): tap("enter")     # New game → Episode → Skill
pump(2); shot("start")
a, t = len(data), time.time(); hold(["w"], 1.5); hold(["right"], 0.5); hold(["w"], 1.0); rate("walk", a, t); shot("walk")
a, t = len(data), time.time()
hold(["ctrl"], 0.5); shot("fire"); hold(["ctrl"], 1.0); hold(["left"], 0.7); tap("space"); rate("fire", a, t); shot("after")
os.write(fd, b"\x03" if not keyup else b"\x1b[67;0;3;1;8;1_"); at = len(data)
pump(3)
print("終わり:", "ok" if not alive and b"\x1b[?1049l" in data[at:] else "NG", os.waitpid(pid, os.WNOHANG if alive else 0))
for name, r, d in shots:
    s = Term(cols, r, CW, CH); s.feed(d.decode("latin-1"))
    s.png(f"{out}/{name}.png")
