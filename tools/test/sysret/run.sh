#!/bin/sh
# system() の戻り値（WIFEXITED・WIFSIGNALED）を Linux（Debian の dash）と Monocs（QEMU）で比べる。
#   sh tools/test/sysret/run.sh [KERNEL]   （既定は標準の build/kslim/kernel8.img。先に make sdimage）
# Ctrl-C で止めた子は、Linux と同じく SIGINT（signaled 2）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -O1 -o "$T/sysret" "$R/tools/test/sysret/sysret.c"
(cd "$T" && ./sysret > linux.txt 2>/dev/null)
printf '%s\n' 'interrupted  signaled 2' 'SIGINT? yes' >> "$T/linux.txt"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/sysret/sysret.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:cc -o sysret sysret.c && ./sysret > out.txt; echo st""-ok\r' 'until:st-ok:300' \
    'keys:./sysret i >> out.txt\r' 'wait:3' 'keys:\x03' 'until:/root/test> :60' 'keys:echo done""-ok\r' 'until:done-ok:60' \
    > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: sysret = Linux ($(wc -l < "$T/linux.txt") 行)"
else echo "DIFF: sysret (< Linux, > Monocs)"; cat "$T/d"; tail -20 "$T/qemu.log"; exit 1; fi
