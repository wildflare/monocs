#!/usr/bin/env python3
# Wi-Fi の通信がまれに止まる件を測る。Pi 5 から Monocs の Wi-Fi のアドレスへ ping を流し続け、応答が続けて来なかった
# 区間を数える。比べるため、同時にルーターへも流す（そちらも止まれば、Pi 5 かルーターの側）。
# チップの設定を 1 つ、決まった時間ごとに切り替えて、入れた時と切った時を交互に比べる（1 回だけの比べでは決めない）。
#   NOS_HOST=192.168.7.2 python3 tools/test/wifi/stall.py WIFI_ADDR ROUTER 分 回数 [IOVAR 値 値…]
#     例: … 20 12 roam_off 0 1     20 分ずつ、0・1・0・1… と 12 回
# 設定の切り替えと記録の読み出しは USB で行う（Wi-Fi の測定に影響しない。シェルが空いているときだけ）
import os, re, subprocess, sys, time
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
    return subprocess.Popen(["ping", "-D", "-n", "-i", str(STEP), "-s", str(size), addr], stdout=subprocess.PIPE, text=True)

def gaps(p):            # 応答の間があいた所 [(時刻, 秒)] と、応答の数・送った数・いちばん遅い応答（ms）
    p.send_signal(2)
    out = p.communicate()[0]
    got = [(float(t), int(s), float(ms)) for t, s, ms in re.findall(r"\[([\d.]+)\].*icmp_seq=(\d+) .*time=([\d.]+)", out)]
    last, res = None, []
    for t, s, ms in got:
        sent = t - ms / 1000
        if last and sent - last[0] > MIN_GAP and s - last[1] > MIN_GAP / STEP / 2:
            res.append((last[0], sent - last[0]))
        last = (sent, s)
    m = re.search(r"(\d+) packets transmitted", out)
    return res, len(got), int(m[1]) if m else 0, max((g[2] for g in got), default=0)

def main():
    addr, router, minutes, count = sys.argv[1], sys.argv[2], float(sys.argv[3]), int(sys.argv[4])
    var, values = (sys.argv[5], sys.argv[6:]) if len(sys.argv) > 6 else (None, ["-"])
    total = {v: [0, 0.0, 0.0] for v in values}
    for i in range(count):
        v = values[i % len(values)]
        state = nos(f"wifi iovar {var} {v}") if var else ""
        p, q = start(addr, 1000), start(router, 56)
        time.sleep(minutes * 60)
        (g, n, sent, slow), (rg, rn, rsent, _) = gaps(p), gaps(q)
        total[v][0] += len(g); total[v][1] += sum(d for _, d in g); total[v][2] += minutes / 60
        print(f"{time.strftime('%H:%M')} [{state or v}] 止まり {len(g)} 回、落ちた {100 * (1 - n / max(sent, 1)):.2f}%、"
              f"最も遅い {slow:.0f} ms / ルーター {len(rg)} 回、{100 * (1 - rn / max(rsent, 1)):.2f}%", flush=True)
        for t, d in g:
            same = any(abs(t - a) < 2 for a, _ in rg)
            print(f"    {time.strftime('%H:%M:%S', time.localtime(t))} {d:.2f} 秒{'（ルーターへも止まった）' if same else ''}", flush=True)
    for v, (c, s, h) in total.items():
        print(f"合計 {var or ''} {v}: {h:.1f} 時間で {c} 回（1 時間に {c / h:.1f} 回）、止まった時間 {s:.1f} 秒")
    print(nos("wifi status; dmesg | grep wifi | tail -n 5"))

main()
