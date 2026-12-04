#!/bin/sh
# libevent（/usr/lib/event）を実機で試す（2026-12-04。compat_dev.sh の 9。単独でも動く）
#   sh tools/test/event/run.sh
# 1. evtest.c の出力が Linux（gcc -levent。Pi 5 の libevent）と同じ
# 2. evtest http: Monocs の evhttp のサーバーに Pi 5 から curl（GET・POST・404・大きな答え・8 本同時）
# 実機のアドレスは NOS_HOST（なければ 192.168.7.2）
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
N="python3 $R/tools/uart/nos.py"
H=${NOS_HOST:-192.168.7.2}
PORT=20123
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0
gcc -O1 -o "$T/evtest" "$R/tools/test/event/evtest.c" -levent || exit 1
"$T/evtest" > "$T/linux.txt"
$N push "$R/tools/test/event/evtest.c" /tmp/evtest.c > /dev/null || { echo "event: push failed"; exit 1; }
$N --timeout 600 cmd 'cd /tmp; cc -levent -o evtest evtest.c && ./evtest > ev_out.txt; cd /' > "$T/cc.txt" 2>&1
$N cmd 'cat /tmp/ev_out.txt' > "$T/out.txt"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "event: ok ($(wc -l < "$T/out.txt") 行が Linux と同じ)"
else echo "event: DIFF (< Linux, > Monocs)"; cat "$T/cc.txt" "$T/d"; fail=1; fi

# HTTP: 1 + 1 + 1 + 1 + 8 = 12 回答えたら終わる
$N --timeout 120 cmd "timeout 60 /tmp/evtest http $PORT 12" > "$T/srv.txt" 2>&1 &
pid=$!
i=0
until curl -s -m 1 -o /dev/null "http://$H:$PORT/up?cmd=up" 2>/dev/null; do
    i=$((i + 1)); [ $i -gt 30 ] && break; sleep 1
done
{
    curl -s -m 5 "http://$H:$PORT/a/b?cmd=hello"
    curl -s -m 5 -d 'x=12345' "http://$H:$PORT/post?cmd=p"
    curl -s -m 5 -o /dev/null -w '%{http_code}\n' "http://$H:$PORT/?cmd=missing"
    curl -s -m 10 "http://$H:$PORT/?cmd=big" | md5sum
    seq 8 | xargs -P 8 -I{} curl -s -m 10 "http://$H:$PORT/p{}?cmd=c" | sort
} > "$T/http.txt"
wait $pid
{
    printf 'GET /a/b cmd=hello body=0\nPOST /post cmd=p body=7\n404\n'
    { echo "GET / cmd=big body=0"; i=0; while [ $i -lt 20000 ]; do printf 'line %05d\n' $i; i=$((i + 1)); done; } | md5sum
    for i in 1 2 3 4 5 6 7 8; do echo "GET /p$i cmd=c body=0"; done | sort
} > "$T/want.txt"
if diff "$T/want.txt" "$T/http.txt" > "$T/d" && grep -q served "$T/srv.txt"; then echo "event http: ok"
else echo "event http: DIFF"; cat "$T/d" "$T/srv.txt"; fail=1; fi
exit $fail
