#!/bin/sh
# epoll・timerfd（os/libc/epoll.c）を Linux（gcc）と Monocs（QEMU）で動かして比べる（2026-12-04）
#   sh tools/test/epoll/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
# eptest.c の出力（pipe・timerfd・入れ子・EPOLLET・EPOLLONESHOT・誤り・スレッドから書く）が同じ。
# SO_REUSEPORT とソケットは実機で（tools/test/epoll/net.sh。compat_dev.sh の 10）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/epoll
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O1 -pthread -o "$T/eptest" "$D/eptest.c"
"$T/eptest" > "$T/linux.txt"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/eptest.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:cc -o eptest eptest.c && ./eptest > e.txt; ./eptest > e2.txt; echo done""-1\r' 'until:done-1:300' > "$T/qemu.log" 2>&1 || true
fail=0
for f in e e2; do
    mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || echo "($f.txt がない)"
    if diff "$T/linux.txt" "$T/$f.txt" > "$T/d"; then echo "ok: $f = Linux ($(wc -l < "$T/$f.txt") 行)"
    else echo "DIFF: $f (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
done
[ -n "${KEEP:-}" ] && cp -r "$T" "$KEEP"
exit $fail
