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
relative = "-relative" in " ".join(cmd)
def state(wait=0.5):                    # 面、デモか、x、y、z、向き、上下、体力、弾
    pump(wait)
    f = open(frames).read().split("\n")[-2].split()
    return [f[0], int(f[1])] + [float(v) for v in f[2:]]
def check(name, v, lo, hi):
    if frames:
        print("%s %s: %.1f" % ("ok:" if lo <= v <= hi else "NG:", name, v))
def turned(p, q): return (p[5] - q[5] + 180) % 360 - 180        # 右が正
def moved(p, q): return ((p[2] - q[2]) ** 2 + (p[3] - q[3]) ** 2) ** 0.5
def get(wait=0.5): return state(wait) if frames else ["", 0] + [0.0] * 9

pump(90, b"\x1b[5n")
if not player.alive:
    print(data.decode(errors="replace")[-2000:]); sys.exit(1)
pump(2); shot("title")
tap("esc"); shot("menu"); tap("enter"); shot("solo"); tap("enter"); pump(2)     # SOLO → 新しいゲーム
s = get(); shot("start"); check("新しいゲーム（デモではない）", s[1] + (s[0] != "maps/start.bsp"), 0, 0)
def at(u, v):                           # 絵の真ん中から、幅・高さの半分の u・v 倍だけ離れた所へ（絵は 4:3 で真ん中に出る）
    h = rows * CH; w = min(cols * CW, h * 4 / 3); h = w * 3 / 4
    mouse(35, round((cols * CW / 2 + u * w / 2) / CW + 0.5), round((rows * CH / 2 + v * h / 2) / CH + 0.5))
if relative:
    mouse(35, 60, 20); a = get()
    for x in range(60, 77): mouse(35, x, 20)
    b = get(); check("マウスを右へ 160 点で右に 45 度", turned(a, b), 35, 55)
    for x in range(76, 59, -1): mouse(35, x, 20)
    a = get(); check("戻すと戻る", turned(b, a), -55, -35)
    for y in range(20, 15, -1): mouse(35, 60, y)
    b = get(); check("上へ動かすと上を向く", a[6] - b[6], 5, 40)
    for y in range(15, 21): mouse(35, 60, y)
else:                                   # 矢印の場所を狙う。a[9]・a[10] は、サーバーが受け取った撃つ向き
    def aim(p): return (p[5] - p[9] + 180) % 360 - 180
    at(0, -0.2); a = get(); check("真ん中なら、まっすぐ", aim(a), -1, 1)
    at(0.4, -0.2); b = get(); check("右へ 0.4 の所を狙う（度。atan 0.4 = 21.8）", aim(b), 20.5, 23); check("向きは変わらない", turned(a, b), -0.1, 0.1); shot("aim")
    at(-0.4, -0.5); b = get(); check("左も", aim(b), -23, -20.5); check("上を狙う", b[6] - b[10], 8, 20)
    at(0.95, -0.2); pump(0.5); b = get(0.1); check("端では、そちらへ回る", turned(a, b), 40, 200)
    at(0, -0.2); a = get(); b = get(); check("真ん中に戻すと止まる", turned(a, b), -0.1, 0.1)
    at(0.95, -0.2); pump(2.2); a = get(); b = get(); check("動かさなければ、2 秒で止まる", turned(a, b), -0.1, 0.1)
    at(0.4, -0.2); hold(["left"], 0.2); a = get(); check("矢印キーで向きを変えた後は、まっすぐ", aim(a), -0.1, 0.1)
    at(0, -0.2)
a = get(); n, t = len(data), time.time(); hold(["w"], 1.0); hold(["d"], 0.5); hold(["a"], 0.5); rate("walk", n, t); shot("walk"); b = get()
check("w で歩く", moved(a, b), 100, 500)
a = get(); hold(["left"], 0.5); b = get(); check("左の矢印で左を向く", turned(a, b), -120, -20)
k = player.notes; mouse(0, cols // 2, rows // 2 - 3); pump(0.6); shot("fire"); mouse(0, cols // 2, rows // 2 - 3, True); a = get(); check("左のボタンで撃つ（弾）", a[8], 15, 24); print("音の数:", player.notes - k)
def f(n): os.write(fd, b"\x1b[%d;0;0;%d;0;1_" % (111 + n, 1)); pump(0.1); os.write(fd, b"\x1b[%d;0;0;%d;0;1_" % (111 + n, 0)); pump(1)
f(6); a = get(); hold(["s"], 0.5); k = player.notes; n, t = len(data), time.time(); hold(["f"], 2.0); rate("fire", n, t); print("音の数:", player.notes - k); b = get(); check("s で下がる", moved(a, b), 30, 400); check("f で撃つ（弾）", a[8] - b[8], 2, 8)
f(9); pump(1); b = get(); check("F9 で、F6 で残した所に戻る", moved(a, b), 0, 2); check("弾も戻る", a[8] - b[8], 0, 0); shot("loaded")
# ゲーム中に新しいゲームを選ぶと、y か n を聞かれる（2026-12-28 まで、キーが届かず止まっていた）。セーブした所は壁の前なので、後ろへ歩いて見る
a = get(); tap("esc"); tap("enter"); tap("enter"); pump(1); shot("ask"); tap("n", 1); tap("esc"); tap("esc"); hold(["s"], 0.6); b = get(); check("新しいゲームの確認に n で、続きを遊べる", moved(a, b), 30, 500)
tap("esc"); tap("enter"); tap("enter"); pump(1); tap("y", 3); b = get(); check("y で、新しいゲームが始まる（弾が始めの 25）", b[8], 25, 25)
finish()
