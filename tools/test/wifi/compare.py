#!/usr/bin/env python3
# Wi-Fi の止まりを、同じルーターにつないだ 2 台（Monocs と、同じ基板の Linux）で同時に測って比べる。Pi 5 で動かす
#   python3 tools/test/wifi/compare.py 分 ルーター 名前=アドレス 名前=アドレス …
# 先に、それぞれで stream.c を動かしておく（約 300KB/s で送り続ける）。同時に ping も流す（TCP の送り直しの
# 作りの違いが入らない）。止まりが重なった相手の名前も出す: 全部が同時ならルーター・電波、片方だけならその機械。
# 10 分ごとに途中の結果を出す
import sys, time
from stall import MIN_GAP, Stream, gaps, start

def hms(t):
    return time.strftime("%H:%M:%S", time.localtime(t))

def main():
    minutes, router = float(sys.argv[1]), sys.argv[2]
    hosts = dict(a.split("=", 1) for a in sys.argv[3:])
    total = {n: [0, 0.0, 0, 0.0] for n in [*hosts, "ルーター"]}       # TCP の回数・秒、ping の回数・秒
    left, done = minutes, 0.0
    while left > 0.01:
        part = min(left, 10)
        streams = {n: Stream(a) for n, a in hosts.items()}
        pings = {n: start(a, 1000) for n, a in hosts.items()}
        pings["ルーター"] = start(router, 56)
        for s in streams.values():
            s.start()
        time.sleep(part * 60)
        found = []                                                     # (時刻, 秒, 名前, 種類)
        line = []
        for n, s in streams.items():
            s.stop = True
            if time.time() - s.last > MIN_GAP:
                s.gaps.append((s.last, time.time() - s.last))
            found += [(t, d, n, "TCP") for t, d in s.gaps]
            line.append(f"{n} {s.bytes / part / 60 / 1000:.0f} KB/s（切れた {s.drops}）")
        for n, p in pings.items():
            g, got, sent, slow = gaps(p)
            found += [(t, d, n, "ping") for t, d in g]
            line.append(f"ping {n} 落ちた {100 * (1 - got / max(sent, 1)):.2f}% 最も遅い {slow:.0f} ms")
        print(f"{hms(time.time())} " + "、".join(line))
        for t, d, n, kind in sorted(found):
            i = 0 if kind == "TCP" else 2
            total[n][i] += 1
            total[n][i + 1] += d
            other = sorted({m for u, e, m, _ in found if m != n and u < t + d and t < u + e})
            print(f"    {hms(t)} {n:8} {kind:4} {d:.2f} 秒" + (f"  同時に: {'・'.join(other)}" if other else ""))
        sys.stdout.flush()
        left -= part
        done += part
    print(f"合計 {done / 60:.2f} 時間")
    for n, (c, s, pc, ps) in total.items():
        print(f"  {n:8} TCP {c} 回 {s:.1f} 秒、ping {pc} 回 {ps:.1f} 秒")

main()
