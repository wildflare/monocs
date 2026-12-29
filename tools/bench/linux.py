#!/usr/bin/env python3
"""同じ Zero 2 W の Monocs と Linux の速さを、同じソースで比べる（2026-12-29。ユーザーの希望）。約 2 分。
  NOS_HOST=192.168.7.2 python3 tools/bench/linux.py user@192.168.1.60 [--wifi 192.168.1.50] [--only 名前,…] [--force]
Linux の側は ssh の鍵（NOS_SSH_KEY）で入れて、gcc があること。~/bench に送り、その上で gcc -O2 でコンパイルする。
ssh・network は、どちらも Wi-Fi のときだけ比べる。NOS_HOST が USB なら、--wifi に Monocs の Wi-Fi のアドレスを書く（なければ飛ばす）。
Monocs のアプリは 3 コアなので、並列は 3 スレッドどうし。Linux の 4 スレッドは別の行に出す。
測り方は run.py と同じ（関数をそのまま使う）。覚えない。相手を local にすると、この機械の上で動かす（道具を試すとき）
"""
import argparse, io, multiprocessing, os, re, subprocess, sys, tarfile, time, urllib.request
import run as R         # リポジトリの一番上に移る
R.SSH_MB = 8            # Wi-Fi なので少なめに

EXTRA = {
    "primes1": ("素数（1 スレッド）", "ms", False), "primes3": ("素数（3 スレッド）", "ms", False),
    "primes4": ("素数（4 スレッド）", "ms", False), "stream4t": ("STREAM Triad（4 スレッド）", "MB/s", True),
    "wake_rt": ("同じ、main（SCHED_FIFO 80・mlockall）", "us", False),
    "wake_rt_thread": ("同じ、スレッド（SCHED_FIFO 80・mlockall）", "us", False),
}
TEXT = {k: v[:3] for k, v in R.ITEMS.items()} | EXTRA
TEXT["tcp_down"] = ("iperf3 実機 → Pi 5",) + TEXT["tcp_down"][1:]
TEXT["tcp_up"] = ("iperf3 Pi 5 → 実機",) + TEXT["tcp_up"][1:]
TEXT["sd_read"] = ("SD カードから読む（40MB）",) + TEXT["sd_read"][1:]
ORDER = ["coremark", "nbody", "primes1", "primes3", "primes4", "stream1", "stream4", "stream4t", "launch", "sd_write", "sd_read", "sd_small", "sd_sync",
         "ssh_trip", "ssh_login", "ssh_down", "ssh_up", "tcp_down", "tcp_up", "wake_main", "wake_thread", "wake_rt", "wake_rt_thread"]

# Linux でも「run 名前」で動くようにする小さなスクリプトと、コンパイル
RUN = '#!/bin/sh\nn=$(basename "$1" .c); shift\nexec "$(dirname "$0")/$n" "$@"\n'
BUILD = r'''cd "$B" && mkdir -p bin && cp run bin/ && chmod +x bin/run iperf3 && cp iperf3 bin/ &&
G="gcc -w -O2 -mcpu=native" &&
$G -std=gnu17 -DPERFORMANCE_RUN=1 -DITERATIONS=0 '-DFLAGS_STR="-O2"' -Icoremark -o bin/coremark coremark/*.c -lrt &&
$G -std=gnu17 -fopenmp -DSTREAM_ARRAY_SIZE=4000000 -DNTIMES=10 -o bin/stream stream/stream.c &&
$G -o bin/nbody nbody.c -lm && $G -o bin/files files.c && $G -pthread -o bin/latency latency.c && $G -pthread -o bin/primes primes_pthread.c &&
echo built'''

class Side:
    def __init__(self, host, ssh, b, pre=""):
        self.host, self.ssh, self.b, self.pre, self.got = host, ssh, b, pre, {}
    def use(self):
        R.HOST, R.SSH, R.B, R.PRE, R.got = self.host, self.ssh, self.b, self.pre, self.got

def linux_side(target):
    if target == "local":
        b = os.path.abspath(R.SRC + "/local"); os.makedirs(b, exist_ok=True)
        ssh, host = ["bash", "-c"], "127.0.0.1"
    else:
        b, host = "$HOME/bench", target.split("@")[-1]
        ssh = ["ssh", "-F", "/dev/null", "-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "LogLevel=ERROR", "-i", R.KEY, target]
    return Side(host, ssh, b, f'B="{b}"; PATH="$B/bin:$PATH"; export OMP_NUM_THREADS=3; ')

def setup(lin):
    lin.use()
    if "here" not in R.sh("echo here", 20):
        sys.exit("Linux に ssh で入れません: " + R.sh("true", 20).strip())
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as t:
        for d in ("coremark", "stream"):
            t.add(f"{R.SRC}/monocs/{d}", d)
        for f in ("tools/bench/dev/files.c", "tools/timing/latency.c", "cc/test-a64/bench/nbody.c", "samples/primes_pthread.c"):
            t.add(f, os.path.basename(f))
        t.add(R.SRC + "/iperf3-linux", "iperf3")
        i = tarfile.TarInfo("run"); i.size = len(RUN); t.addfile(i, io.BytesIO(RUN.encode()))
    R.sh('mkdir -p "$B" && tar x -C "$B"', input=buf.getvalue())
    out = R.sh(BUILD, 300)
    if not out.rstrip().endswith("built"):
        sys.exit("Linux でコンパイルできません:\n" + out[-1500:])

def check(lin, force):
    lin.use()
    model = R.sh("tr -d '\\0' < /proc/device-tree/model").strip()
    isolated = R.sh("cat /sys/devices/system/cpu/isolated").strip()
    for _ in range(20):     # 起動や前の測定の直後なら、落ち着くまで待つ
        load = float(R.sh("cat /proc/loadavg").split()[0])
        if load <= 0.5:
            break
        time.sleep(2)
    mhz = R.sh("cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq").strip()
    print(f"Linux: {model}、{R.sh('uname -r').strip()}、最大 {int(mhz) // 1000 if mhz.isdigit() else '?'} MHz"
          f"（{R.sh('cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor').strip()}）、{R.sh('gcc --version').splitlines()[0]}")
    bad = []
    if "Zero 2 W" not in model:
        bad.append("Zero 2 W ではない")
    if isolated:
        bad.append(f"コア {isolated} が切り離されている（cmdline.txt の isolcpus）ので、並列の数字が悪く出る")
    if load > 0.5:
        bad.append(f"ほかのものが動いている（load {load}）")
    for b in bad:
        print("注意: " + b)
    if bad and not force:
        sys.exit("--force で続ける")

# ---- 測る（run.py にないもの） ----

def primes(linux):
    out = "".join(R.sh("run primes" if linux else "run /usr/share/samples/primes_pthread.c") for _ in range(2))
    for n in (1, 3, 4) if linux else (1, 3):
        R.put(f"primes{n}", min(float(x) for x in re.findall(rf"^{n} thread\(s\).*?(\d+) ms", out, re.M)))

def memory(linux):
    R.memory()
    if linux:
        R.put("stream4t", max(float(R.find(r"Triad:\s+([\d.]+)", R.sh("OMP_NUM_THREADS=4 run stream"), "stream")) for _ in range(2)))

def wake(linux):
    R.wake()
    if linux and R.HOST != "127.0.0.1":
        for name, opt in (("wake_rt", ""), ("wake_rt_thread", "-t 2")):
            out = R.sh(f'sudo -n "$B/bin/latency" -i 1001 -D 4 -p 80 -m {opt}')
            v = [float(x) for x in re.findall(r"max\s+([\d.]+)", out)]
            if not v or "could not" in out:
                raise RuntimeError("latency（sudo）: " + out[-300:])
            R.put(name, max(v))

def plain(f):
    return lambda linux: f()

GROUPS = {"cpu": plain(R.cpu), "primes": primes, "memory": memory, "launch": plain(R.launch), "files": plain(R.files),
          "ssh": plain(R.ssh), "network": plain(R.network), "wake": wake}

WIRELESS = ("ssh", "network")

def measure(side, names, linux):    # → (測れた数字, 失敗の数)
    side.use(); failed = 0
    for n in names:
        t = time.time(); head = f"  {'Linux ' if linux else 'Monocs'} {n}"
        try:
            GROUPS[n](linux); print(f"{head}: {time.time() - t:.0f} 秒", flush=True)
        except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as e:
            failed += 1; print(f"{head}: 失敗: {e}", flush=True)
    return side.got, failed

def ratio(r):
    return f"{r:,.0f}" if r >= 10 else f"{r:.2f}"

def report(mon, lin):
    print("\n" + " " * 44 + f"{'Monocs':>10}{'Linux':>10}")
    for k in ORDER:
        m, l = mon.got.get(k), lin.got.get(k)
        if m is None and l is None:
            continue
        text, unit, more = TEXT[k]
        line = f"  {R.pad(text, 42)}" + "".join(f"{R.num(v) if v is not None else '-':>10}" for v in (m, l)) + f" {R.pad(unit, 7)}"
        if m and l:
            r = m / l if more else l / m        # 1 より大きければ Monocs が速い
            line += "ほぼ同じ" if 0.95 < r < 1.05 else f"Monocs が {ratio(r)} 倍速い" if r > 1 else f"Linux が {ratio(1 / r)} 倍速い"
        print(line)
    print("コンパイラは Monocs が slimcc、Linux が gcc -O2。SD カードは別のカードで、ファイルシステムも違う（FAT32 と ext4 など）。")

def main():
    ap = argparse.ArgumentParser(usage=__doc__.replace("%", "%%"))
    ap.add_argument("linux"); ap.add_argument("--wifi"); ap.add_argument("--only"); ap.add_argument("--force", action="store_true")
    a = ap.parse_args()
    names = a.only.split(",") if a.only else list(GROUPS)
    if bad := [n for n in names if n not in GROUPS]:
        sys.exit(f"{bad[0]}: ない名前です（{' '.join(GROUPS)}）")
    if not os.path.isdir(R.SRC + "/monocs"):
        sys.exit("先に sh tools/bench/fetch.sh")
    mon, lin = Side(R.HOST, R.SSH, R.B), linux_side(a.linux)
    usb = R.HOST.startswith("192.168.7.")
    if usb and "app 1" in urllib.request.urlopen(f"http://{R.HOST}/.status", timeout=5).read().decode() and not a.force:
        sys.exit("Monocs でアプリが動いています（--force で続ける）")
    net = Side(a.wifi, R.SSH[:-1] + ["monocs@" + a.wifi], R.B) if a.wifi else None if usb else mon
    if net:
        net.got = mon.got
    check(lin, a.force); setup(lin)
    mon.use()
    if "files.c" not in R.sh(f"ls {R.B} 2>/dev/null"):
        R.push()
    print(f"Monocs: {R.sh('uname -r').strip()}、ARM {R.find(r'measured\s+(\d+) MHz', R.sh('clock'), 'clock')} MHz")
    # 機械の中だけで済むものは、2 台を同時に測る（別々の機械なので、互いに影響しない）。ssh・network は Pi 5 と電波を使うので順番に
    inside = [n for n in names if n not in WIRELESS]
    with multiprocessing.get_context("fork").Pool(2) as pool:
        both = pool.starmap(measure, [(mon, inside, False), (lin, inside, True)])
    failed = 0
    for side, (got, bad) in zip((mon, lin), both):
        side.got.update(got); failed += bad
    for n in [n for n in names if n in WIRELESS]:
        if not net:
            print(f"  {n}: 飛ばす（Monocs が USB。--wifi に Wi-Fi のアドレスを）")
            continue
        for side, linux in ((net, False), (lin, True)):
            got, bad = measure(side, [n], linux)
            side.got.update(got); failed += bad
    report(mon, lin)
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
