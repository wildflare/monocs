#!/usr/bin/env python3
# わざと途切れを起こして、戻った後にすぐ流れ始めるかを実機で測る（os/net/tcp_loss.c の tcp_loss_timer の確かめ。約 1 分半）。
# 先に、それぞれで stream.c を動かしておく。Pi 5 で動かす（sudo で nft を使う）:
#   python3 tools/test/wifi/hwgap.py 名前=アドレス …
# stream（ポート 5001）から届く TCP だけを決まった秒数捨て、やめてから次のデータが届くまでの時間を出す。
# 捨てる規則は自分の表（gaptest）に置き、終わったら消す
import socket, subprocess, sys, threading, time
PORT = 5001

def nft(rules):
    subprocess.run(["sudo", "-n", "nft", "-f", "-"], input=rules, text=True, check=True)

def receive(name, addr):
    with socket.create_connection((addr, PORT), 5) as s:
        s.settimeout(60)
        while s.recv(65536):
            arrived[name].append(time.time())

hosts = dict(a.split("=", 1) for a in sys.argv[1:])
arrived = {n: [] for n in hosts}
for x in hosts.items():
    threading.Thread(target=receive, args=x, daemon=True).start()
time.sleep(3)
try:
    for sec in (0.7, 1.5, 3, 6) * 3:
        begin = time.time()
        nft("table ip gaptest {\n chain c {\n  type filter hook input priority 0;\n"
            f"  ip saddr {{ {', '.join(hosts.values())} }} tcp sport {PORT} drop;\n }}\n}}\n")
        time.sleep(sec)
        nft("delete table ip gaptest\n")
        end = time.time()
        time.sleep(max(4, sec))
        after = {n: next((t - end for t in a if t > end), None) for n, a in arrived.items()}
        print(f"{end - begin:.2f} 秒途切れ → " +
              "、".join(f"{n} 戻らず" if t is None else f"{n} {t:.2f} 秒後" for n, t in after.items()), flush=True)
finally:
    subprocess.run(["sudo", "-n", "nft", "delete", "table", "ip", "gaptest"], stderr=subprocess.DEVNULL)
