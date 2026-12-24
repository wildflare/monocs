#!/usr/bin/env python3
# Wi-Fi の通信がまれに止まる件を測る。Pi 5 から Monocs の Wi-Fi のアドレスへ ping を流し続け、応答が続けて来なかった
# 区間を数える。比べるため、同時にルーターへも流す（そちらも止まれば、Pi 5 かルーターの側）。
# Monocs の側からもルーターへ流す（USB の ssh で ping を動かす。その間、実機のシェルは使えない）。
# チップの設定を 1 つ、決まった時間ごとに切り替えて、入れた時と切った時を交互に比べる（1 回だけの比べでは決めない）。
#   NOS_HOST=192.168.7.2 python3 tools/test/wifi/stall.py WIFI_ADDR ROUTER 分 回数 [IOVAR 値 値…]
#     例: … 20 12 roam_off 0 1     20 分ずつ、0・1・0・1… と 12 回
# STREAM=1 を付けると、Monocs のサービス stream.c（約 300KB/s で送り続ける）からも同時に受け、データの来なかった区間を
# 数える（ssh で出力を流し続けたときと同じ形。前に止まりを見たのはこのとき）
# 設定の切り替えと記録の読み出しは USB で行う（Wi-Fi の測定に影響しない。シェルが空いているときだけ）
import os, re, socket, subprocess, sys, tempfile, threading, time
R = os.path.abspath(os.path.dirname(__file__) + "/../../..")
MIN_GAP = 0.4           # 秒。これ以上続けて応答がなければ「止まった」
STEP = 0.02

def nos(cmd):
    try:
        r = subprocess.run(["python3", R + "/tools/uart/nos.py", "cmd", " " + cmd], capture_output=True, text=True, timeout=30)
        return r.stdout.strip()
    except subprocess.TimeoutExpired:
        return "(実機が使われている)"

def start(addr, size):
    # 出力はファイルへ。パイプのまま読まずにいると、64KB（十数秒分）で ping が書けずに止まり、その後は何も測らない
    # （2026-12-24 まで、この誤りで「ping は止まらない」と見ていた）
    f = tempfile.TemporaryFile("w+")
    p = subprocess.Popen(["ping", "-D", "-n", "-i", str(STEP), "-s", str(size), addr], stdout=f, text=True)
    p.log = f
    return p

def gaps(p):            # 応答の間があいた所 [(時刻, 秒)] と、応答の数・送った数・いちばん遅い応答（ms）
    p.send_signal(2)
    p.wait()
    p.log.seek(0)
    out = p.log.read()
    got = [(float(t), int(s), float(ms)) for t, s, ms in re.findall(r"\[([\d.]+)\].*icmp_seq=(\d+) .*time=([\d.]+)", out)]
    last, res = None, []
    for t, s, ms in got:
        sent = t - ms / 1000
        if last and sent - last[0] > MIN_GAP and s - last[1] > MIN_GAP / STEP / 2:
            res.append((last[0], sent - last[0]))
        last = (sent, s)
    m = re.search(r"(\d+) packets transmitted", out)
    return res, len(got), int(m[1]) if m else 0, max((g[2] for g in got), default=0)

class Far(threading.Thread):        # Monocs からルーターへの ping（USB の ssh で動かし、応答の届いた時刻で見る）
    def __init__(self, router, sec):
        super().__init__(daemon=True)
        self.gaps, self.n, self.last = [], 0, None
        key = os.path.expanduser(os.environ.get("NOS_SSH_KEY", "~/.ssh/id_ecdsa_monocs"))
        self.p = subprocess.Popen(["ssh", "-i", key, "-o", "IdentitiesOnly=yes", "-o", "BatchMode=yes",
                                   "monocs@" + os.environ.get("NOS_HOST", "192.168.7.2"),
                                   f"timeout {int(sec)} ping -n -i {STEP} {router}"], stdout=subprocess.PIPE, text=True)
    def run(self):
        for line in self.p.stdout:
            if "icmp_seq" not in line:
                continue
            t = time.time()
            if self.last and t - self.last > MIN_GAP:
                self.gaps.append((self.last, t - self.last))
            self.last, self.n = t, self.n + 1

class Stream(threading.Thread):     # 受け続けて、間があいた所を覚える。切れたら、つなぎ直す
    def __init__(self, addr):
        super().__init__(daemon=True)
        self.addr, self.stop, self.bytes, self.gaps, self.drops, self.last = addr, False, 0, [], 0, time.time()
    def run(self):
        while not self.stop:
            try:
                with socket.create_connection((self.addr, 5001), timeout=5) as s:
                    s.settimeout(20)
                    while not self.stop:
                        d = s.recv(65536)
                        t = time.time()
                        if not d:
                            break
                        if t - self.last > MIN_GAP:
                            self.gaps.append((self.last, t - self.last))
                        self.last = t
                        self.bytes += len(d)
            except OSError:
                pass
            if not self.stop:
                self.drops += 1
                time.sleep(0.2)

def main():
    addr, router, minutes, count = sys.argv[1], sys.argv[2], float(sys.argv[3]), int(sys.argv[4])
    var, values = (sys.argv[5], sys.argv[6:]) if len(sys.argv) > 6 else (None, ["-"])
    total = {v: [0, 0.0, 0.0] for v in values}
    stream = os.environ.get("STREAM") == "1"
    if stream:
        subprocess.run(["python3", R + "/tools/uart/nos.py", "push", R + "/tools/test/wifi/stream.c", "/root/stream.c"],
                       check=True, stdout=subprocess.DEVNULL)
        print(nos("svc start /root/stream.c"))
    for i in range(count):
        v = values[i % len(values)]
        state = nos(f"wifi iovar {var} {v}") if var else ""
        p, q = start(addr, 1000), start(router, 56)
        far = Far(router, minutes * 60 - 2)
        far.start()
        st = Stream(addr) if stream else None
        if st:
            st.start()
        time.sleep(minutes * 60)
        if st:
            st.stop = True
            if time.time() - st.last > MIN_GAP:         # 終わりのときに止まっていた
                st.gaps.append((st.last, time.time() - st.last))
        (g, n, sent, slow), (rg, rn, rsent, _) = gaps(p), gaps(q)
        total[v][0] += len(g); total[v][1] += sum(d for _, d in g); total[v][2] += minutes / 60
        print(f"{time.strftime('%H:%M')} [{state or v}] 止まり {len(g)} 回、落ちた {100 * (1 - n / max(sent, 1)):.2f}%、"
              f"最も遅い {slow:.0f} ms / ルーター {len(rg)} 回、{100 * (1 - rn / max(rsent, 1)):.2f}%", flush=True)
        if st:
            print(f"    受けたデータ {st.bytes / minutes / 60 / 1000:.0f} KB/s、止まり {len(st.gaps)} 回、切れた {st.drops} 回"
                  + "".join(f"\n      {time.strftime('%H:%M:%S', time.localtime(t))} {d:.2f} 秒" for t, d in st.gaps), flush=True)
            total[v][0] += len(st.gaps) - len(g); total[v][1] += sum(d for _, d in st.gaps) - sum(d for _, d in g)
        print(f"    Monocs → ルーター: 応答 {far.n} 個、止まり {len(far.gaps)} 回"
              + "".join(f"\n      {time.strftime('%H:%M:%S', time.localtime(t))} {d:.2f} 秒" for t, d in far.gaps), flush=True)
        for t, d in g:
            same = any(abs(t - a) < 2 for a, _ in rg)
            print(f"    {time.strftime('%H:%M:%S', time.localtime(t))} {d:.2f} 秒{'（ルーターへも止まった）' if same else ''}", flush=True)
    for v, (c, s, h) in total.items():
        print(f"合計 {var or ''} {v}: {h:.1f} 時間で {c} 回（1 時間に {c / h:.1f} 回）、止まった時間 {s:.1f} 秒")
    if stream:
        print(nos("svc stop stream; rm /root/stream.c"))
    print(nos("wifi status; dmesg | grep wifi | tail -n 5"))

if __name__ == "__main__":
    main()
