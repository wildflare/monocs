#!/bin/sh
# アプリの終わりと重なった Ctrl-C が、消えずにシェルの行を止めるか（2026-12-24）。QEMU で。
#   sh tools/test/ctrlc/run.sh [KERNEL]   （先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/ctrlc/late.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 100 'until:/> :120' \
    'keys:cd /root/test; cc -o late late.c; echo bu""ilt\r' 'until:built:120' 'until:test> :20' \
    'keys:for i in 1 2 3 4 5; do echo turn $i >> t.txt; ./late; done; echo bad >> t.txt\r' 'wait:2' \
    'keys:echo rc $? >> t.txt\r' 'wait:1' \
    'keys:while :; do ./late; done\r' 'wait:2' 'keys:echo rc $? >> t.txt\r' 'wait:1' \
    'keys:./late nest >> t.txt\r' 'wait:3' 'keys:\r' 'wait:1' 'keys:echo al""ive >> t.txt; echo en""d\r' 'until:end:20' 'wait:1' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/t.txt "$T/t.txt" 2>/dev/null || echo "(t.txt がない)"
cat > "$T/want.txt" <<'W'
turn 1
rc 130
rc 130
nest-parent stopped
alive
W
if diff "$T/want.txt" "$T/t.txt"; then echo "ok: アプリの終わりと重なった Ctrl-C"
else echo "DIFF: ctrlc (< 期待, > Monocs)"; tail -20 "$T/log"; exit 1; fi
