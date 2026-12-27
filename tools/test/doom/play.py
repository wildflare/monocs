#!/usr/bin/env python3
# DOOM（tools/port/doom.sh）を、Sixel を出せてキーを離したことも届く端末のまねの中で遊んでみる:
#   python3 tools/test/doom/play.py OUTDIR [COLSxROWS] -- COMMAND...     例: -- ssh -t root@192.168.7.2 doom
# 新しいゲームを始め、歩き、撃ち、扉の前で「使う」を押し、終わる。その間の絵を OUTDIR/*.png に。1 秒ごとの絵の数・送る量・
# 音の数を出す。環境変数: KEYUP=0 なら離したことの届かない端末、LAG=ミリ秒 なら絵の答えを遅らせる
# MOUSE=ファイル（DOOM_FRAMES と同じもの）なら、メニューから先をマウスでして、向きが正しく変わるかも調べる
import math, os, sys, time
import player
from player import *

pump(60, b"\x1b[5n"); t0 = time.time()
if not player.alive:
    print(data.decode(errors="replace")[-2000:]); sys.exit(1)
pump(1.5); shot("title")
def click(b=0): mouse(b, 60, 10); pump(0.1); mouse(b, 60, 10, True); pump(0.7)     # メニューでは、動かさずに押す
if os.environ.get("MOUSE"):         # メニューもマウスで: 開く、2 つ下（Load game）へ、2 つ上へ
    click()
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
    if "-relative" not in cmd:          # 矢印の場所を撃つ（向きは変わらない）。最後の欄が、撃つ向きのずれ
        def aim(): pump(0.3); v = int(open(os.environ["MOUSE"]).read().split("\n")[-2].split()[8], 16); return (v - (v >> 31 << 32)) * 360 / 2**32
        w = min(cols * CW, (rows * CH - 6) * 4 / 3)
        check("矢印の場所を撃つ（度。右が負）", aim(), -math.degrees(math.atan((76 - 0.5 - cols / 2) * CW / (w / 2))) - 1.5, -math.degrees(math.atan((76 - 0.5 - cols / 2) * CW / (w / 2))) + 1.5)
        check("向きは変わらない", turned(a, angle()), -1, 1)
        mouse(35, 60, 20)
        for x in range(60, 60 + int(w / CW / 2 * 0.95)): mouse(35, x, 20)
        b = angle(); check("端では、そちらへ回る", turned(a, b) % 360, 30, 300); mouse(35, cols // 2, 20); a = angle(); check("真ん中で止まる", turned(a, angle()), -1, 1)
        shot("mouse1"); mouse(0, 60, 20); pump(0.2); mouse(0, 60, 20, True); pump(0.15); shot("mouse2"); finish(); sys.exit()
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
finish()
