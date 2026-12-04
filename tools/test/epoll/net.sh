#!/bin/sh
# epoll とソケット・SO_REUSEPORT を実機で試す（2026-12-04。compat_dev.sh の 10。単独でも動く）
#   sh tools/test/epoll/net.sh      （実機のアドレスは NOS_HOST、なければ 192.168.7.2）
# eptest net: SO_REUSEPORT の待ち受け 2 つを epoll で待ち、Pi 5 からの 3 つの接続に 1 行ずつ返す
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
N="python3 $R/tools/uart/nos.py"
H=${NOS_HOST:-192.168.7.2}
PORT=20124
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
$N push "$R/tools/test/epoll/eptest.c" /tmp/eptest.c > /dev/null || { echo "epoll net: push failed"; exit 1; }
$N --timeout 300 cmd 'cd /tmp; cc -o eptest eptest.c' > "$T/cc.txt" 2>&1
$N --timeout 120 cmd "timeout 60 /tmp/eptest net $PORT" > "$T/srv.txt" 2>&1 &
pid=$!
python3 - "$H" "$PORT" > "$T/cli.txt" <<'PY'
import socket, sys, time
h, port = sys.argv[1], int(sys.argv[2])
for i in range(40):
    try:
        socket.create_connection((h, port), timeout=1).close()
        break
    except OSError:
        time.sleep(1)
# 上の確かめの接続も 1 つ数える（空の行が返る）
for msg in ["hello 1", "hello 2"]:
    s = socket.create_connection((h, port), timeout=10)
    s.sendall(msg.encode() + b"\n")
    data = b""
    while True:
        d = s.recv(1024)
        if not d:
            break
        data += d
    print(data.decode().strip())
PY
wait $pid
cat > "$T/want.txt" <<'W'
reuseport 0 bind 0 listen 0
reuseport 0 bind 0 listen 0
without reuseport: refused
ready
served 3
W
printf 'got hello 1\ngot hello 2\n' > "$T/wantc.txt"
if diff "$T/want.txt" "$T/srv.txt" > "$T/d" && diff "$T/wantc.txt" "$T/cli.txt" >> "$T/d"; then echo "epoll net: ok"
else echo "epoll net: DIFF"; cat "$T/cc.txt" "$T/d"; exit 1; fi
