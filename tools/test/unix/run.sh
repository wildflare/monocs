#!/bin/sh
# 名前を付ける AF_UNIX の試験（tools/test/unix/untest.c）を Linux（gcc・glibc）と
# Monocs（QEMU）で動かして比べる（2026-12-18）。
#   sh tools/test/unix/run.sh [KERNEL]   （既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -O1 -Wall -o "$T/untest" "$R/tools/test/unix/untest.c" -lpthread
(cd "$T" && timeout 60 ./untest < /dev/null > linux.txt)

cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/unix/untest.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 100 120 'until:/> :120' \
    'keys:cd /root/test; timeout 60 run untest.c < /dev/null > out.txt; echo "rc=$?"; echo shell""-ok\r' \
    'until:shell-ok:600' screen > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
[ -n "$KEEP" ] && cp "$T/qemu.log" "$KEEP"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then
    echo "ok: untest = Linux ($(wc -l < "$T/linux.txt") 行)"
else
    echo "DIFF: untest (< Linux, > Monocs)"; cat "$T/d"; tail -20 "$T/qemu.log"; exit 1
fi
