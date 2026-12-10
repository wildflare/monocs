#!/bin/sh
# dup・dup2・dup3・F_DUPFD の試験（tools/test/dup/duptest.c）を Linux（gcc・glibc）と Monocs（QEMU）で動かして比べる。
#   sh tools/test/dup/run.sh [KERNEL]   （既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
# 標準出力はファイルに、標準入力は /dev/null に向けて動かす。終わった後のシェルの出力が元に戻っていることも見る
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -O1 -Wall -o "$T/duptest" "$R/tools/test/dup/duptest.c"
(cd "$T" && ./duptest < /dev/null > linux.txt)

cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/dup/duptest.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 100 120 'until:/> :120' \
    'keys:cd /root/test; cc -o duptest duptest.c && ./duptest < /dev/null > out.txt; echo after > after.txt; echo shell""-ok\r' \
    'until:shell-ok:600' \
    'keys:./duptest < /dev/null; echo term""-ok\r' 'until:term-ok:120' screen > "$T/qemu.log" 2>&1 || true
for f in out after; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || echo "($f.txt がない)"; done
fail=0
[ -n "$KEEP" ] && cp "$T/qemu.log" "$KEEP"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: duptest = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: duptest (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
if [ "$(cat "$T/after.txt" 2>/dev/null)" = after ]; then echo "ok: shell redirect after"; else echo "DIFF: シェルのリダイレクト"; fail=1; fi
# 画面: ファイルに向けて動かした回は何も出ない。端末で動かした回は、ファイルに向けた間の出力（captured・raw）だけが出ない
S=$(sed -n '/shell-ok/,$p' "$T/qemu.log")
if grep -aq "shell-ok" "$T/qemu.log" && ! grep -a "invalid pointer\|exception" "$T/qemu.log" &&
   echo "$S" | grep -aq "back to stdout" && echo "$S" | grep -aq "stderr to stdout" && echo "$S" | grep -aq "^done" &&
   ! echo "$S" | grep -aq "^captured\|^raw" && echo "$S" | grep -aq "term-ok"; then
    echo "ok: screen"
else
    echo "DIFF: 画面"; tail -40 "$T/qemu.log"; fail=1
fi
exit $fail
