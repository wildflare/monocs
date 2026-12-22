#!/bin/sh
# IPv6 の試験（tools/test/ipv6/ip6test.c）を Linux（gcc・glibc）と Monocs で動かして比べる。
#   sh tools/test/ipv6/run.sh [KERNEL]   （QEMU。既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
#   NOS_HOST=… sh tools/test/ipv6/run.sh hw   （実機。nos.py で送って動かす）
# QEMU には USB の機器がないので、口はループバックだけ（os/net/net.c の net_init）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O1 -Wall -pthread -o "$T/ip6test" "$R/tools/test/ipv6/ip6test.c"
(cd "$T" && ./ip6test > linux.txt)
fail=0
[ -n "$KEEP" ] && trap 'cp "$T/qemu.log" "$KEEP" 2>/dev/null; rm -rf "$T"' EXIT
if [ "$K" = hw ]; then
    python3 "$R/tools/uart/nos.py" push "$R/tools/test/ipv6/ip6test.c" /tmp/ip6test.c > /dev/null
    python3 "$R/tools/uart/nos.py" cmd 'cd /tmp && cc -o ip6test ip6test.c && ./ip6test > ip6.txt; cat ip6.txt' > "$T/out.txt" || true
    tr -d '\r' < "$T/out.txt" > "$T/out2.txt" && mv "$T/out2.txt" "$T/out.txt"
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$R/tools/test/ipv6/ip6test.c" "$R/tools/test/ipv6/cmds.sh" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
        'keys:cd /root/test; cc -o ip6test ip6test.c && timeout 60 ./ip6test > out.txt; ip addr show lo > ip.txt; sh cmds.sh > cmds.txt 2>&1; echo ip6""-done\r' \
        'until:ip6-done:150' screen > "$T/qemu.log" 2>&1 || true
    mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
    mcopy -n -i "$P" ::/root/test/ip.txt "$T/ip.txt" 2>/dev/null || echo "(ip.txt がない)"
    if grep -q "inet6 ::1/128 scope host" "$T/ip.txt" 2>/dev/null; then echo "ok: ip addr show lo (inet6)"; else echo "DIFF: ip"; cat "$T/ip.txt"; fail=1; fi
    mcopy -n -i "$P" ::/root/test/cmds.txt "$T/cmds.txt" 2>/dev/null || echo "(cmds.txt がない)"
    if diff "$R/tools/test/ipv6/cmds.expect" "$T/cmds.txt" > "$T/d"; then echo "ok: ping・ip・ss・nc・host"; else echo "DIFF: cmds (< expect, > Monocs)"; cat "$T/d"; fail=1; fi
    grep -a "invalid pointer\|exception" "$T/qemu.log" && fail=1
fi
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: ip6test = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: ip6test (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
exit $fail
