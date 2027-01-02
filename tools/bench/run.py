#!/usr/bin/env python3
"""実機の速さをまとめて測り、前の版と比べる（2026-12-28。ユーザーの希望）。約 1 分半。
  sh tools/bench/fetch.sh                          初めの 1 回: CoreMark・STREAM・iperf3 を取ってきて build/bench に
  NOS_HOST=192.168.7.2 python3 tools/bench/run.py [--push] [--only 名前,…] [--no-save] [--force]
  python3 tools/bench/run.py --history [名前]      覚えている数字を、版ごとに
結果は tools/bench/history.tsv に足し（日時・版・つなぎ方・項目・値）、同じつなぎ方の、1 つ前の版の中央値と比べる。
「遅い」「速い」の印は、項目ごとのふだんの揺れ（下の表の %）を超えたときだけ。印が付いたら、もう一度測ってから考える。
--push は、実機の /root/bench のソースを送り直す（なければ自分で送る）。アプリが動いているときは止まる（--force で続ける）
"""
import argparse, os, re, socket, statistics, subprocess, sys, time, urllib.request

os.chdir(os.path.dirname(os.path.abspath(__file__)) + "/../..")
HOST = os.environ.get("NOS_HOST", "192.168.7.2")
KEY = os.environ.get("NOS_SSH_KEY", os.path.expanduser("~/.ssh/id_ecdsa_monocs"))
SSH = ["ssh", "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes", "-o", "LogLevel=ERROR", "-i", KEY, "monocs@" + HOST]
HISTORY, SRC = "tools/bench/history.tsv", "build/bench"
B = "/root/bench"
SSH_MB = 20     # ssh で送る・受け取る量
PRE = ""        # 行の前に付けるもの（linux.py が使う）

# 項目: (説明, 単位, 大きいほうがよいか, ふだんの揺れ %)
ITEMS = {
    "coremark":    ("CoreMark（整数の計算、1 コア）", "回/秒", True, 3),
    "nbody":       ("nbody（小数の計算、1 コア）", "秒", False, 3),
    "stream1":     ("STREAM Copy（メモリの写し、3 コア）", "MB/s", True, 10),
    "stream4":     ("STREAM Triad（メモリの計算、3 コア）", "MB/s", True, 5),
    "primes_mc":   ("素数（3 コア）", "ms", False, 3),
    "doom":        ("DOOM のデモ", "枚/秒", True, 3),
    "compile":     ("コンパイル（iperf_api.c）", "ms", False, 3),
    "launch":      ("小さなコマンドの起動", "ms", False, 8),
    "boot":        ("起動からシェルまで（カーネルの中）", "秒", False, 10),
    "sd_write":    ("SD カードに書く（40MB）", "MB/s", True, 40),
    "sd_read":     ("SD カードから読む（40MB）", "MB/s", True, 10),
    "sd_small":    ("小さなファイル（作る・読む・消す）", "個/秒", True, 15),
    "sd_sync":     ("小さなファイルの後の sync（カードの待ち）", "ms", False, 1500),
    "ssh_trip":    ("ssh の 1 往復（つないだまま）", "ms", False, 20),
    "ssh_login":   ("ssh でつないで 1 行", "ms", False, 8),
    "ssh_down":    ("ssh で受け取る", "MB/s", True, 5),
    "ssh_up":      ("ssh で送り込む", "MB/s", True, 5),
    "tcp_down":    ("iperf3 Monocs → Pi 5", "Mbit/s", True, 5),
    "tcp_up":      ("iperf3 Pi 5 → Monocs", "Mbit/s", True, 5),
    "wake_main":   ("1ms ごとに起きる遅れの最大（main）", "us", False, 400),
    "wake_thread": ("1ms ごとに起きる遅れの最大（スレッド）", "us", False, 400),
}
got = {}

def sh(cmd, timeout=90, **o):
    p = subprocess.run(SSH + [PRE + cmd], capture_output=True, timeout=timeout, **o)
    return p.stdout.decode(errors="replace") + p.stderr.decode(errors="replace")

def put(name, value):
    got[name] = float(value)

def find(pattern, text, what):
    m = re.search(pattern, text)
    if not m:
        raise RuntimeError(f"{what}: 数字が見つからない\n{text[-500:]}")
    return m[1]

def real(text, what):       # time の real（秒）
    m = re.search(r"real\s+(\d+)m([\d.]+)s", text)
    if not m:
        raise RuntimeError(f"{what}: 時間が見つからない\n{text[-500:]}")
    return int(m[1]) * 60 + float(m[2])

# ---- 測る ----

def cpu():
    out = sh(f"cd {B}; run coremark")
    if "Correct operation validated" not in out:
        raise RuntimeError("coremark: 計算の確かめが通らない\n" + out[-800:])
    put("coremark", find(r"Iterations/Sec\s*:\s*([\d.]+)", out, "coremark"))
    put("nbody", min(real(sh(f"cd {B}; time run nbody.c"), "nbody") for _ in range(2)))

def memory():
    outs = [sh(f"cd {B}; run stream") for _ in range(2)]
    for out in outs:
        if "Solution Validates" not in out:
            raise RuntimeError("stream: 計算の確かめが通らない\n" + out[-800:])
    put("stream1", max(float(find(r"Copy:\s+([\d.]+)", o, "stream")) for o in outs))      # まれに 1 回だけ 2 割ほど遅い
    put("stream4", max(float(find(r"Triad:\s+([\d.]+)", o, "stream")) for o in outs))

def cores():
    out = "".join(sh("run /usr/share/samples/primes_mc.c") for _ in range(2))
    put("primes_mc", min(float(x) for x in re.findall(r"3 core\(s\).*?(\d+) ms", out)))

def doom():
    if "doom" not in sh("ls /root/apps"):
        print("  （/root/apps/doom がないので飛ばす）")
        return
    sh("cat /root/apps/doom/freedoom1.wad > /dev/null; run -n /root/apps/doom > /dev/null 2>&1")     # データを読み、コンパイルを済ませておく
    put("doom", find(r"\(([\d.]+) fps\)", sh("cd /tmp; doom -timedemo demo1 2>&1 | grep -a fps"), "doom"))

def launch():
    n = 40
    loop = "for i in " + " ".join(map(str, range(n))) + "; do basename x > /dev/null; done"
    put("launch", 1000 / n * min(real(sh("time " + loop), "launch") for _ in range(3)))

def tools():
    put("compile", 1000 * min(real(sh(f"cd {B}; time cc -c -o /dev/null iperf3/iperf_api.c"), "compile") for _ in range(4)))
    launch()
    log = sh("cat /var/log/dmesg")
    began = {m[2]: float(m[1]) for m in re.finditer(r"\[\s*([\d.]+)\] svc: starting (\S+)", log)}
    built = [m[2] for m in re.finditer(r"\[\s*([\d.]+)\] svc: started (\S+)", log) if float(m[1]) - began.get(m[2], 1e9) > 1]
    if built:   # コンパイラの変わったカーネルに入れ替えた直後の 1 回だけ。ふだんの起動とは比べられない
        print(f"（起動の時間は飛ばす: 起動の間にコンパイルした {' '.join(built)}。もう一度起動すれば測れる）", end="")
    else:
        put("boot", find(r"\[\s*([\d.]+)\] Monocs \S+ shell", log, "boot"))

def files():
    out = "".join(sh(f"cd {B}; run files.c {B}") for _ in range(2))
    for k in ("write", "read", "small"):
        v = [float(x) for x in re.findall(rf"^{k} ([\d.]+)", out, re.M)]
        if not v:
            raise RuntimeError("files: " + out[-500:])
        put("sd_" + k, max(v))
    put("sd_sync", statistics.median(float(x) for x in re.findall(r"^small_sync ([\d.]+)", out, re.M)))

def ssh():
    def once():
        t = time.time(); sh("true"); return 1000 * (time.time() - t)
    put("ssh_login", statistics.median(once() for _ in range(7)))
    # つないだままの 1 往復: 1 行ずつ送り、同じ行が返るまで（cat は届いた分をすぐ返す）
    p = subprocess.Popen(SSH + ["cat"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
    trip = []
    for i in range(60):
        t = time.time(); p.stdin.write(b"%d\n" % i); back = p.stdout.readline(); trip.append(1000 * (time.time() - t))
        if back != b"%d\n" % i:
            raise RuntimeError(f"ssh: 返った行が違う（{back!r}）")
    p.stdin.close(); p.wait(10)
    put("ssh_trip", statistics.median(trip[10:]))
    mb = SSH_MB
    data = os.urandom(1 << 20) * mb
    sh("cat > /tmp/bench.in", input=data)
    down, up = [], []
    for _ in range(2):
        t = time.time(); r = subprocess.run(SSH + ["cat /tmp/bench.in"], capture_output=True, timeout=90).stdout; down.append(time.time() - t)
        if r != data:
            raise RuntimeError(f"ssh: 受け取った中身が違う（{len(r)} バイト）")
        t = time.time(); sh("cat > /dev/null", input=data); up.append(time.time() - t)
    sh("rm /tmp/bench.in")
    put("ssh_down", mb / min(down)); put("ssh_up", mb / min(up))

def network():
    s = socket.create_connection((HOST, 22), timeout=5); me = s.getsockname()[0]; s.close()    # 相手から見た、こちらのアドレス
    for port, (name, opt) in enumerate((("tcp_down", ""), ("tcp_up", "-R")), 5301):
        srv = subprocess.Popen([SRC + "/iperf3-linux", "-s", "-1", "-p", str(port)], stdout=subprocess.DEVNULL)
        try:
            time.sleep(0.3)
            out = sh(f"cd {B}; timeout 25 run iperf3 -c {me} -p {port} -t 4 -O 1 -f m {opt}", 40)
            put(name, find(r"([\d.]+) Mbits/sec\s+(?:\d+\s+)?" + ("receiver" if opt else "sender"), out, "iperf3"))
        finally:
            srv.kill(); srv.wait()

def wake():
    # main の遅れの最大は、起きる時刻が OS の 10ms ごとのタイマー割り込みに重なった回で決まる（約 1µs）。間隔 1001µs なら
    # ずれが 1µs ずつ動き、10,000 回（10 秒）ですべての位置を通る。4 秒では 4 割しか通らず、始めた位置で 0.2 か 1.2 に
    # 分かれていた（2027-01-02 まで）。スレッドのコアにはタイマーの割り込みがないので、4 秒のまま
    for name, opt in (("wake_main", "-D 11"), ("wake_thread", "-D 4 -t 2")):
        out = sh(f"cd {B}; run latency.c -i 1001 {opt}", 40)
        v = [float(x) for x in re.findall(r"max\s+([\d.]+)", out)]
        if not v:
            raise RuntimeError("latency: " + out[-500:])
        put(name, max(v))

GROUPS = {"cpu": cpu, "memory": memory, "cores": cores, "doom": doom, "tools": tools, "files": files, "ssh": ssh, "network": network, "wake": wake}

# ---- 覚える・比べる ----

def load():
    rows = []
    if os.path.exists(HISTORY):
        for l in open(HISTORY, encoding="utf-8"):
            f = l.rstrip("\n").split("\t")
            if len(f) == 5 and not l.startswith("#"):
                rows.append((f[0], f[1], f[2], f[3], float(f[4])))
    return rows

def num(v):
    return f"{v:,.0f}" if abs(v) >= 100 else f"{v:.1f}" if abs(v) >= 10 else f"{v:.2f}"

def width(s):
    return sum(2 if ord(c) > 0x2000 else 1 for c in s)

def pad(s, n, right=False):
    sp = " " * max(0, n - width(s))
    return sp + s if right else s + sp

def report(version, link, rows):
    old = [r for r in rows if r[2] == link and r[1] != version]
    before = old[-1][1] if old else None
    print(f"\n{version}（{link}）" + (f" と、前の {before}" if before else "（比べる前の版はまだない）"))
    flagged = 0
    for name, (text, unit, more, noise) in ITEMS.items():
        if name not in got:
            continue
        line = f"  {pad(text, 42)}{pad(num(got[name]), 10, True)} {pad(unit, 8)}"
        prev = [r[4] for r in old if r[1] == before and r[3] == name]
        if not prev:        # 前の版で測っていない項目は、測ってあるいちばん新しい版と
            for v in dict.fromkeys(r[1] for r in reversed(old)):
                prev = [r[4] for r in old if r[1] == v and r[3] == name]
                if prev:
                    break
        if prev:
            p = statistics.median(prev)
            change = 100 * (got[name] - p) / p
            better = change > 0 if more else change < 0
            mark = "" if abs(change) <= noise else "  速い" if better else "  遅い ←"
            flagged += bool(mark) and not better
            line += f"{pad(num(p), 10, True)} {change:+6.1f}%{mark}"
        print(line)
    if flagged:
        print(f"遅くなった項目が {flagged} 個あります。もう一度測って、続けて出るかを見てください")
    return flagged

def history(name):
    rows = load()
    for k in ITEMS:
        if name and k != name:
            continue
        seen = dict.fromkeys((r[1], r[2]) for r in rows if r[3] == k)
        if seen:
            print(f"{ITEMS[k][0]}（{ITEMS[k][1]}）")
        for v, link in seen:
            x = [r[4] for r in rows if (r[1], r[2], r[3]) == (v, link, k)]
            print(f"  {pad(v, 26)}{pad(link, 7)}{pad(num(statistics.median(x)), 10, True)}" + (f"  ({len(x)} 回: {num(min(x))}〜{num(max(x))})" if len(x) > 1 else ""))

def push():
    if not os.path.isdir(SRC + "/monocs"):
        sys.exit("先に sh tools/bench/fetch.sh")
    nos = ["python3", "tools/uart/nos.py"]
    env = dict(os.environ, NOS_HOST=HOST)
    subprocess.run(nos + ["pushdir", SRC + "/monocs", B], check=True, stdout=subprocess.DEVNULL, env=env)
    for f in ("tools/bench/dev/files.c", "tools/timing/latency.c", "cc/test-a64/bench/nbody.c"):
        subprocess.run(nos + ["push", f, B + "/" + os.path.basename(f)], check=True, stdout=subprocess.DEVNULL, env=env)

def main():
    ap = argparse.ArgumentParser(usage=__doc__.replace("%", "%%"))
    ap.add_argument("--push", action="store_true"); ap.add_argument("--only"); ap.add_argument("--no-save", action="store_true")
    ap.add_argument("--force", action="store_true"); ap.add_argument("--history", nargs="?", const="")
    a = ap.parse_args()
    if a.history is not None:
        return history(a.history)
    names = a.only.split(",") if a.only else list(GROUPS)
    if bad := [n for n in names if n not in GROUPS]:
        sys.exit(f"{bad[0]}: ない名前です（{' '.join(GROUPS)}）")
    st = urllib.request.urlopen(f"http://{HOST}/.status", timeout=5).read().decode() if HOST.startswith("192.168.7.") else ""
    if "app 1" in st and not a.force:
        sys.exit("実機でアプリが動いています（--force で続ける）")
    version = sh("uname -r").strip()
    link = "usb" if HOST.startswith("192.168.7.") else "wifi"
    if a.push or "files.c" not in sh(f"ls {B} 2>/dev/null"):
        push()
    clock = find(r"measured\s+(\d+) MHz", sh("clock"), "clock")
    print(f"{version}、{link}、ARM {clock} MHz")
    if clock != "1000":
        print("注意: CPU が 1000MHz で動いていないので、前の数字と比べられません")
    failed = 0
    for n in names:
        t = time.time(); print(f"  {n} …", end="", flush=True)
        try:
            GROUPS[n](); print(f" {time.time() - t:.0f} 秒")
        except (RuntimeError, subprocess.TimeoutExpired) as e:
            failed += 1; print(f" 失敗: {e}")
    rows = load()
    slow = report(version, link, rows)
    if not a.no_save and clock == "1000" and got:
        new = not os.path.exists(HISTORY)
        with open(HISTORY, "a", encoding="utf-8") as f:
            if new:
                f.write("# tools/bench/run.py が足す: 日時、版、つなぎ方、項目、値（単位は run.py の ITEMS）\n")
            when = time.strftime("%Y-%m-%d %H:%M")
            f.writelines(f"{when}\t{version}\t{link}\t{k}\t{v:.6g}\n" for k, v in got.items())
    elif not a.no_save:
        print(f"保存していません（CPU の測定値 {clock} MHz、測れた項目 {len(got)} 個）")
    return 1 if failed else 2 if slow else 0

if __name__ == "__main__":
    sys.exit(main())
