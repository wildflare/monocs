#!/usr/bin/env python3
# Quake（tools/port/quake.sh）を、端末のまね（../doom/player.py）の中で遊んでみる。設定の残っていない HOME で動かすこと:
#   python3 tools/test/quake/play.py OUTDIR [COLSxROWS] -- COMMAND...     例: -- ssh -t monocs@192.168.7.2 quake
# 新しいゲームを始め、歩き、撃ち、セーブして読み、終わる。その間の絵を OUTDIR/*.png に。
# FRAMES=ファイル（同じ機械で動かすとき。QUAKE_FRAMES も同じファイルに）なら、位置・向き・弾が正しく変わるかも調べる
import os, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../doom"))
import player
from player import *

frames = os.environ.get("FRAMES")
def state(wait=0.5):                    # 面、デモか、x、y、z、向き、上下、体力、弾
    pump(wait)
    f = open(frames).read().split("\n")[-2].split()
    return [f[0], int(f[1])] + [float(v) for v in f[2:]]
def check(name, v, lo, hi):
    if frames:
        print("%s %s: %.1f" % ("ok:" if lo <= v <= hi else "NG:", name, v))
def turned(p, q): return (p[5] - q[5] + 180) % 360 - 180        # 右が正
def moved(p, q): return ((p[2] - q[2]) ** 2 + (p[3] - q[3]) ** 2) ** 0.5
def get(): return state() if frames else ["", 0] + [0.0] * 7

pump(90, b"\x1b[5n")
if not player.alive:
    print(data.decode(errors="replace")[-2000:]); sys.exit(1)
pump(2); shot("title")
tap("esc"); shot("menu"); tap("enter"); shot("solo"); tap("enter"); pump(2)     # SOLO → 新しいゲーム
s = get(); shot("start"); check("新しいゲーム（デモではない）", s[1] + (s[0] != "maps/start.bsp"), 0, 0)
mouse(35, 60, 20); a = get()
for x in range(60, 77): mouse(35, x, 20)
b = get(); check("マウスを右へ 160 点で右に 45 度", turned(a, b), 35, 55)
for x in range(76, 59, -1): mouse(35, x, 20)
a = get(); check("戻すと戻る", turned(b, a), -55, -35)
for y in range(20, 15, -1): mouse(35, 60, y)
b = get(); check("上へ動かすと上を向く", a[6] - b[6], 5, 40)
for y in range(15, 21): mouse(35, 60, y)
a = get(); n, t = len(data), time.time(); hold(["w"], 1.0); hold(["d"], 0.5); hold(["a"], 0.5); rate("walk", n, t); shot("walk"); b = get()
check("w で歩く", moved(a, b), 100, 500)
a = get(); hold(["left"], 0.5); b = get(); check("左の矢印で左を向く", turned(a, b), -120, -20)
mouse(0, 60, 20); pump(0.6); shot("fire"); mouse(0, 60, 20, True); a = get(); check("左のボタンで撃つ（弾）", a[8], 15, 24)
def f(n): os.write(fd, b"\x1b[%d;0;0;%d;0;1_" % (111 + n, 1)); pump(0.1); os.write(fd, b"\x1b[%d;0;0;%d;0;1_" % (111 + n, 0)); pump(1)
f(6); a = get(); hold(["s"], 0.5); hold(["f"], 1.0); b = get(); check("s で下がる", moved(a, b), 30, 400); check("f で撃つ（弾）", a[8] - b[8], 1, 5)
f(9); pump(1); b = get(); check("F9 で、F6 で残した所に戻る", moved(a, b), 0, 2); check("弾も戻る", a[8] - b[8], 0, 0); shot("loaded")
finish()
