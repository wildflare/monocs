#!/bin/sh
# ループバック（127.0.0.1）の試験（tools/test/loopback/lotest.c）を Linux（gcc・glibc）と Monocs で動かして比べる。
#   sh tools/test/loopback/run.sh [KERNEL]   （QEMU。既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
#   NOS_HOST=… sh tools/test/loopback/run.sh hw   （実機。nos.py で送って動かす）
# QEMU には USB の機器がないので、口はループバックだけ（os/net/net.c の net_init）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -O1 -Wall -pthread -o "$T/lotest" "$R/tools/test/loopback/lotest.c"
(cd "$T" && ./lotest > linux.txt)
fail=0
[ -n "$KEEP" ] && trap 'cp "$T/qemu.log" "$KEEP" 2>/dev/null; rm -rf "$T"' EXIT
if [ "$K" = hw ]; then
    python3 "$R/tools/uart/nos.py" push "$R/tools/test/loopback/lotest.c" /tmp/lotest.c > /dev/null
    python3 "$R/tools/uart/nos.py" cmd 'cd /tmp && cc -o lotest lotest.c && ./lotest > lo.txt; cat lo.txt' > "$T/out.txt" || true
    tr -d '\r' < "$T/out.txt" > "$T/out2.txt" && mv "$T/out2.txt" "$T/out.txt"
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$R/tools/test/loopback/lotest.c" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
        'keys:cd /root/test; cc -o lotest lotest.c && timeout 60 ./lotest > out.txt; ip addr show lo > ip.txt; echo lo""-done\r' \
        'until:lo-done:150' screen > "$T/qemu.log" 2>&1 || true
    mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
    mcopy -n -i "$P" ::/root/test/ip.txt "$T/ip.txt" 2>/dev/null || echo "(ip.txt がない)"
    if grep -q "inet 127.0.0.1/8 scope host lo" "$T/ip.txt" 2>/dev/null; then echo "ok: ip addr show lo"; else echo "DIFF: ip"; cat "$T/ip.txt"; fail=1; fi
    grep -a "invalid pointer\|exception" "$T/qemu.log" && fail=1
fi
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: lotest = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: lotest (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
exit $fail
