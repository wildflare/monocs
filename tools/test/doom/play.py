#!/usr/bin/env python3
# DOOM（tools/port/doom.sh）を、Sixel を出せてキーを離したことも届く端末のまねの中で遊んでみる:
#   python3 tools/test/doom/play.py OUTDIR [COLSxROWS] -- COMMAND...     例: -- ssh -t root@192.168.7.2 doom
# 新しいゲームを始め、歩き、撃ち、扉の前で「使う」を押し、終わる。その間の絵を OUTDIR/*.png に。1 秒ごとの絵の数・送る量・
# 音の数を出す。環境変数: KEYUP=0 なら離したことの届かない端末、LAG=ミリ秒 なら絵の答えを遅らせる
# MOUSE=ファイル（DOOM_FRAMES と同じもの）なら、メニューから先をマウスでして、向きが正しく変わるかも調べる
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
stamps = []                     # 絵の届いた時刻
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
            if m[1] == b"5n":
                stamps.append(time.time())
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
def mouse(b, x, y, up=False): os.write(fd, b"\x1b[<%d;%d;%d%s" % (b, x, y, b"m" if up else b"M")); pump(0.03)
def click(b=0): mouse(b, 60, 20); pump(0.1); mouse(b, 60, 20, True); pump(0.7)
if os.environ.get("MOUSE"):         # メニューもマウスで: 開く、2 つ下（Load game）へ、2 つ上へ
    click(); mouse(35, 60, 10)
    for y in range(10, 36): mouse(35, 60, y)
    pump(0.5); shot("menudown")
    for y in range(35, 9, -1): mouse(35, 60, y)
    pump(0.5); shot("menu"); click(); click(2); pump(0.5); shot("menuback"); click(); click(); click()
else:
    tap("esc"); shot("menu")
    for _ in range(3): tap("enter")     # New game → Episode → Skill
pump(2)
if not os.environ.get("MOUSE"):         # 面の始まりの溶ける絵（約 1 秒）の間も、絵が届き続けるか（届いてからの返事を読まないと止まる）
    late = [x for x in stamps if x > time.time() - 2.6]
    gap = max((b - a for a, b in zip(late, late[1:])), default=9)
    print("%s 面の始まりの絵の、いちばん長い間 %.2f 秒" % ("ok:" if gap < 0.5 else "NG:", gap))
shot("start")
if os.environ.get("MOUSE"):         # マウスだけの試験: 環境変数 MOUSE は、DOOM_FRAMES に書くファイル（同じ機械で動かすとき）
    def angle():
        pump(0.6)
        return int(open(os.environ["MOUSE"]).read().split("\n")[-2].split()[5], 16) * 360 / 2**32
    def turned(a, b): return (a - b + 180) % 360 - 180      # 右が正
    ok = 0
    def check(name, v, lo, hi):
        global ok
        print("%s %s: %.0f" % ("ok:" if lo <= v <= hi else "NG:", name, v)); ok += lo <= v <= hi
    mouse(35, 60, 20); a = angle()
    for x in range(60, 77): mouse(35, x, 20)
    b = angle(); check("右へ 16 ます（絵の幅の 1/4）", turned(a, b), 35, 55)
    for x in range(76, 59, -1): mouse(35, x, 20)
    a = angle(); check("戻すと戻る", turned(b, a), -55, -35)
    for y in range(20, 30): mouse(35, 60, y)
    b = angle(); check("上下では回らない", turned(a, b), -1, 1)
    def place(): return [int(v, 16) - (int(v, 16) >> 31 << 32) for v in open(os.environ["MOUSE"]).read().split("\n")[-2].split()[2:4]]
    def walked(p, q): return ((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2) ** 0.5 / 65536
    modern = "-modern" in cmd
    p = place()
    for y in range(29, 14, -1): mouse(35, 60, y)
    b = angle(); q = place(); check("前へ動かすと歩く" if not modern else "前へ動かしても歩かない", walked(p, q), 0 if modern else 30, 1 if modern else 400)
    mouse(2, 60, 15); a = angle(); p = place()
    for x in range(60, 66): mouse(34, x, 15)
    b = angle(); q = place(); mouse(2, 65, 15, True)
    if not modern:
        check("右を押している間は回らない", turned(a, b), -1, 1); check("右を押している間は横歩き", walked(p, q), 10, 400)
    pump(0.5); mouse(35, 100, 20); a = angle(); check("離れた所から入っても回らない", turned(b, a), -1, 1)
    for x in range(100, 121): mouse(35, x, 20)
    pump(2.5); b = angle(); pump(0.7); check("端では回り続けて、止まる", turned(b, angle()), -1, 1)
    print("   端での分も含めて", round(turned(a, b)), "度")
    shot("mouse1"); mouse(0, 60, 20); pump(0.2); mouse(0, 60, 20, True); pump(0.15); shot("mouse2"); pump(1)
    mouse(65, 60, 20); pump(1.5); shot("mouse3")
a, t = len(data), time.time(); hold(["w"], 1.5); hold(["right"], 0.5); hold(["w"], 1.0); rate("walk", a, t); shot("walk")
a, t = len(data), time.time()
hold(["ctrl"], 0.5); shot("fire"); hold(["ctrl"], 1.0); hold(["left"], 0.7); tap("space"); rate("fire", a, t); shot("after")
os.write(fd, b"\x03" if not keyup else b"\x1b[67;0;3;1;8;1_"); at = len(data)
pump(3)
print("終わり:", "ok" if not alive and b"\x1b[?1049l" in data[at:] else "NG", os.waitpid(pid, os.WNOHANG if alive else 0))
for name, r, d in shots:
    s = Term(cols, r, CW, CH); s.feed(d.decode("latin-1"))
    s.png(f"{out}/{name}.png")
