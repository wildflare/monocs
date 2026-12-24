#!/bin/sh
# fclose しないで終わったとき（main から戻る・exit・スレッドの exit）と fflush(NULL) が、開いたままの FILE を書き出すか。
# _exit では書き出さない。ef.c を Linux（gcc）と Monocs（QEMU）で動かして比べる（2026-12-24）
#   sh tools/test/exitflush/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/exitflush
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir "$T/l"
gcc -std=gnu2x -O1 -pthread -o "$T/l/ef" "$D/ef.c"
(cd "$T/l" && sh "$D/lines.sh" > ../linux.txt 2>&1)
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/ef.c" "$D/lines.sh" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:cc -o ef ef.c && sh lines.sh > out.txt 2>&1; mem | grep locks > locks.txt; dmesg | grep -e "does not stop" -e "does not own" > bad.txt; echo done""-1\r' 'until:done-1:200' > "$T/qemu.log" 2>&1 || true
fail=0
for f in out locks bad; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || : > "$T/$f.txt"; done
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: 終わるときの書き出し = Linux ($(wc -l < "$T/out.txt") 行)"
else echo "DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
grep -q 'FILE locks: [0-3] of 256' "$T/locks.txt" || { echo "NG: ロックが残った: $(cat "$T/locks.txt")"; fail=1; }
[ -s "$T/bad.txt" ] && { echo "NG: ロックの数が合わない"; sort -k2 "$T/bad.txt" | uniq -cf1 | head -5; fail=1; }
exit $fail
