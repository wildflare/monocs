#!/bin/sh
# 端末の read とシグナル（EINTR・SA_RESTART）、短い眠りだけのプログラムへのシグナル（shortsleep.c）の試験を、Linux と Monocs（QEMU）で動かして比べる（2026-12-22）。
#   sh tools/test/ttyintr/run.sh [KERNEL]   （先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/ttyintr
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -D_GNU_SOURCE -O1 -Wall -o "$T/ttyintr" "$D/ttyintr.c"
(cd "$T" && timeout 40 python3 - <<'P'
import os, pty, sys
pid, fd = pty.fork()
if pid == 0:
    os.execv('./ttyintr', ['ttyintr'])
buf = b''
for mark, keys in ((b'ready 1', b'ab'), (b'ready 2', b'c\r'), (None, None), (b'ready 4', None), (b'ready 5', b'xy\r'), (b'ttyintr-done', None)):
    if mark is None:
        import time; time.sleep(2); os.write(fd, b'def\r'); continue
    while mark not in buf:
        buf += os.read(fd, 4096)
    if keys:
        os.write(fd, keys)
P
)
mv "$T/out.txt" "$T/linux.txt"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/ttyintr.c" "$D/shortsleep.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 100 'until:/> :120' \
    'keys:cd /root/test; cc -o ttyintr ttyintr.c && ./ttyintr\r' 'until:ready 1:120' 'keys:ab' 'until:ready 2:20' 'keys:c\r' \
    'wait:3' 'keys:def\r' 'until:ready 4:20' 'until:ready 5:20' 'keys:xy\r' 'until:ttyintr-done:20' 'keys:run shortsleep.c > short.txt; echo short""-done\r' 'until:short-done:60' 'wait:1' > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
if diff "$T/linux.txt" "$T/out.txt"; then echo "ok: ttyintr = Linux ($(wc -l < "$T/linux.txt") 行)"
else echo "DIFF: ttyintr (< Linux, > Monocs)"; tail -20 "$T/qemu.log"; exit 1; fi
gcc -O1 -Wall -o "$T/shortsleep" "$D/shortsleep.c"
"$T/shortsleep" > "$T/linux.txt"
mcopy -n -i "$P" ::/root/test/short.txt "$T/short.txt" 2>/dev/null || echo "(short.txt がない)"
if diff "$T/linux.txt" "$T/short.txt"; then echo "ok: 短い眠りの間のシグナル = Linux"; else echo "DIFF: shortsleep"; exit 1; fi
