#!/bin/sh
# perf wait（待ち時間を場所ごとに。os/kernel/waitprof.c）: waits.c の、わかっている待ちが正しい場所と長さで出るか。
# pipe の待ちが、書かれたらすぐ終わるか（10ms ごとのタイマーまで気づかない、が出ないか。cpu_wake_waiters）も
#   sh tools/test/waitprof/run.sh [KERNEL|hw]    （QEMU は先に make sdimage。hw は実機。NOS_HOST）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/waitprof
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
if [ "$1" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    $N push "$D/waits.c" /tmp/waits.c > /dev/null
    $N --timeout 90 cmd 'perf wait -n 40 run /tmp/waits.c 2>&1; perf wait -n 40 basename x 2>&1 | head -3' > "$T/out"
else
    K=${1:-$R/build/kslim/kernel8.img}
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/waits.c" ::/root/test/
    mcopy -o -i "$P" "$(dirname "$K")/kernel8.sym" ::/boot/
    python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 120 -- 'cd /root/test; perf wait -n 40 run waits.c 2>&1; perf wait -n 40 basename x 2>&1 | head -3' > "$T/out" 2>&1 || true
fi
tr -d '\r' < "$T/out" | python3 "$D/check.py" "$1" || { cat "$T/out"; exit 1; }
