#!/usr/bin/env python3
# stall.py の STREAM=1 と一緒に流し、データが止まった前後の TCP のパケットを書き出す（Pi 5 で、sudo が要る）
#   sudo python3 tools/test/wifi/tcpgap.py 口 WIFI_ADDR 分 [止まりの数]      例: wlan0 … 30 10
# 新しいデータ（前より先の番号）が 0.4 秒以上来なかったら、その前の 40 個から、再び流れ始めた後の 25 個までを出す。
# 出すのは時刻・向き・番号・確認番号・窓・長さ・印だけ（中身は見ない）
import socket, struct, sys, time
from collections import deque
iface, addr, minutes, want = sys.argv[1], socket.inet_aton(sys.argv[2]), float(sys.argv[3]), int(sys.argv[4]) if len(sys.argv) > 4 else 1000
s = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.htons(3))      # ETH_P_ALL: 送ったものも見る
s.bind((iface, 0))
s.settimeout(1)
s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
hist, after, base, top, last, n, out = deque(maxlen=40), 0, None, None, None, 0, 0
end = time.time() + minutes * 60

def show(p):
    t, d, seq, ack, win, ln, fl = p
    print(f"  {time.strftime('%H:%M:%S', time.localtime(t))}{t % 1:.4f}"[:-1].replace("0.", ".", 1)
          + f" {d} seq {(seq - base) & 0xFFFFFFFF if d == '<' else '-':>10} len {ln:>5} ack {(ack - base) & 0xFFFFFFFF if d == '>' else '-':>10} win {win:>6} {fl}")

while time.time() < end and n < want:
    try:
        b = s.recv(200)
    except socket.timeout:
        continue
    t = time.time()
    if len(b) < 54 or b[12:14] != b"\x08\x00" or b[23] != 6 or addr not in (b[26:30], b[30:34]):
        continue
    i = 14 + (b[14] & 15) * 4
    sp, dp, seq, ack, off, fl, win = struct.unpack("!HHIIBBH", b[i:i + 16])
    if 5001 not in (sp, dp):
        continue
    total = struct.unpack("!H", b[16:18])[0]
    ln, d = total - (b[14] & 15) * 4 - (off >> 4) * 4, "<" if sp == 5001 else ">"
    flags = "".join(c for k, c in enumerate("FSRPAU") if fl >> k & 1)
    sack = ""
    o, e = i + 20, min(i + (off >> 4) * 4, len(b))
    while o + 1 < e:                        # SACK の選択肢
        if b[o] == 0: break
        if b[o] == 1: o += 1; continue
        if b[o] == 5 and base is not None:
            for k in range(o + 2, min(o + b[o + 1], e) - 7, 8):
                l, r = struct.unpack("!II", b[k:k + 8]); sack += f" sack {(l - base) & 0xFFFFFFFF}-{(r - base) & 0xFFFFFFFF}"
        o += max(b[o + 1], 2)
    if d == "<" and (base is None or fl & 2):
        base, top, last = seq, seq, t
    if base is None:
        continue
    p = (t, d, seq, ack, win, ln, flags + sack)
    hist.append(p)
    new = d == "<" and ln > 0 and ((seq + ln - top) & 0xFFFFFFFF) < 1 << 31 and seq + ln != top
    if new:
        # ここで「新しい」は、これまででいちばん先の番号を越えたもの。再送だけが届いている間は止まりとみなす
        if t - last > 0.4:
            n += 1
            print(f"--- 止まり {n}: {time.strftime('%H:%M:%S', time.localtime(last))} から {t - last:.2f} 秒")
            for q in hist: show(q)
            after = 25
        elif after:
            show(p); after -= 1
        top, last = (seq + ln) & 0xFFFFFFFF, t
    elif after:
        show(p); after -= 1
    sys.stdout.flush()
print(f"{n} 回")
