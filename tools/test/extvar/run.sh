#!/bin/sh
# ほかのファイル・OS の変数と関数の番地（a.c・b.c）を Linux（gcc・glibc）と Monocs で比べる。アプリは GOT を通さず adrp で直接読む
# （SlimccOptions の near_externs。2026-12-27）。弱い参照がないときは 0 になるので、最後に 0 番地を読んで止まる
#   sh tools/test/extvar/run.sh [KERNEL]   （QEMU。先に make sdimage）
#   NOS_HOST=… sh tools/test/extvar/run.sh hw   （実機）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/extvar
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -D_GNU_SOURCE -w -o "$T/ext" "$D/a.c" "$D/b.c"
"$T/ext" > "$T/linux.txt" 2>/dev/null && { echo "Linux で止まらない"; exit 1; }
CMD='run -D_GNU_SOURCE ../ext > run.txt; echo $? >> run.txt; cc -D_GNU_SOURCE -o e a.c b.c && ./e > exe.txt; echo $? >> exe.txt; cat run.txt; cat exe.txt; echo ext""-done'
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in a.c b.c; do $N push "$D/$f" /tmp/ext/$f > /dev/null; done
    $N cmd " cd /tmp/ext; $CMD" > "$T/out.log" 2>&1 || true
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    mmd -i "$T/sd.img@@1048576" ::/root/ext
    mcopy -i "$T/sd.img@@1048576" "$D/a.c" "$D/b.c" ::/root/ext/
    timeout 100 python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 60 -- "cd /root/ext" "$CMD" > "$T/out.log" 2>&1 || true
fi
{ cat "$T/linux.txt"; echo 139; cat "$T/linux.txt"; echo 139; } > "$T/want.txt"
tr -d '\r' < "$T/out.log" | sed -n '/^[0-9]* [0-9]* one three/,/^ext-done/p' | grep -v '^ext-done\|^\*\*\*\|^ *at \|^ *from \|^ *[0-9]* |' > "$T/got.txt"
if diff "$T/want.txt" "$T/got.txt" > "$T/d"; then echo "ok: ほかのファイル・OS の変数と関数 = Linux ($(wc -l < "$T/linux.txt") 行、run と cc -o)"
else echo "DIFF (< Linux, > Monocs)"; cat "$T/d"; tail -n 30 "$T/out.log"; exit 1; fi
