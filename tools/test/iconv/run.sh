#!/bin/sh
# iconv の試験（tools/test/iconv/ictest.c）を Linux（gcc・glibc）と Monocs（QEMU）で動かして比べる。
#   sh tools/test/iconv/run.sh [KERNEL] [SDIMG]   （既定は標準の slimcc 版 build/kslim/kernel8.img と build/sdcard.img）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
IMG=${2:-$R/build/sdcard.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -O1 -Wall -o "$T/ictest" "$R/tools/test/iconv/ictest.c"
"$T/ictest" > "$T/linux.txt"
cp "$IMG" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/iconv/ictest.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 100 120 'until:/> :120' \
    'keys:cd /root/test; run -liconv ictest.c > out.txt; echo done""-ok\r' 'until:done-ok:600' > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
[ -n "${KEEP:-}" ] && cp "$T/out.txt" "$KEEP"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: ictest = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: ictest (< Linux, > Monocs)"; cat "$T/d"; tail -5 "$T/qemu.log"; exit 1; fi
