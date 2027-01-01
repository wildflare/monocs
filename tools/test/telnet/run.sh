#!/bin/sh
# telnet から別の telnet の画面を引き継ぐ（takeover.c）
#   sh tools/test/telnet/run.sh [KERNEL]   （既定は標準の slimcc 版を QEMU で。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}; F=$R/tools/test/telnet/takeover.c
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$F" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
    'keys:cd /root/test; svc; timeout 50 run takeover.c 2> out.txt; echo tel""-done\r' 'until:tel-done:90' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/" || tail -30 "$T/log"
cat "$T/out.txt"
grep -q "^ok: telnet takeover" "$T/out.txt"
