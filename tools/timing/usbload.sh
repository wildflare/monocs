#!/bin/sh
# USB イーサネットで受け取り続ける間の、main（コア 0）とスレッドの遅れと、アプリの実行中の転送の速さ（実機）
#   NOS_HOST=192.168.7.2 sh tools/timing/usbload.sh [秒]    （既定 10 秒ずつ。全部で約 1 分）
# 受け取り: TCP のエコー（ポート 7。カーネルの中だけで済む）と、HTTP の PUT（サービスと SD カードも通る）
R=$(cd "$(dirname "$0")/../.." && pwd); H=192.168.7.2; SEC=${1:-10}
export NOS_HOST=$H
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
head -c 5000000 /dev/urandom > "$T/f"
n() { python3 "$R/tools/uart/nos.py" "$@"; }
n push "$R/tools/timing/latency.c" /tmp/latency.c > /dev/null
n cmd ' run /tmp/latency.c -D 1 > /dev/null; uname -r; uptime'
cat > "$T/echo.py" <<'P'
import socket, sys, threading, time
s = socket.create_connection((sys.argv[1], 7)); end = time.time() + float(sys.argv[2]); got = 0
d = bytes(65536)
def rx():
    global got
    while True:
        b = s.recv(65536)
        if not b: return
        got += len(b)
t = threading.Thread(target=rx); t.start(); t0 = time.time()
while time.time() < end: s.sendall(d)
s.shutdown(socket.SHUT_WR); t.join(20)
print(f"  echo {got / (time.time() - t0) / 1e6:.1f} MB/s each way")
P
# $1 = 名前、$2 = latency の引数、$3 = 負荷
one() {
    echo "== $1"
    n cmd " run /tmp/latency.c -D $SEC $2" > "$T/out" & p=$!
    sleep 1.5
    case $3 in
    echo) python3 "$T/echo.py" $H $((SEC - 3)) ;;
    put) e=$(($(date +%s) + SEC - 3)); while [ "$(date +%s)" -lt $e ]; do
            curl -s -o /dev/null -w '%{speed_upload}\n' -T "$T/f" http://$H/tmp/up.bin; done |
            awk '{ s += $1 } END { if (NR) printf "  PUT %.1f MB/s (%d times)\n", s / NR / 1e6, NR }' ;;
    get) e=$(($(date +%s) + SEC - 3)); while [ "$(date +%s)" -lt $e ]; do
            curl -s -o /dev/null -w '%{speed_download}\n' http://$H/tmp/up.bin; done |
            awk '{ s += $1 } END { if (NR) printf "  GET %.1f MB/s (%d times)\n", s / NR / 1e6, NR }' ;;
    esac
    wait $p; cat "$T/out"
}
one "main, idle" "" none
one "main, TCP echo" "" echo
one "main, HTTP PUT" "" put
one "main, HTTP GET" "" get
one "2 threads, TCP echo" "-t 2" echo
n cmd ' uptime; usb | grep -E "ethernet"; rm /tmp/up.bin /tmp/latency.c'
