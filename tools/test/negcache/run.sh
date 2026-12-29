#!/bin/sh
# ないとわかっているパスの覚えと、ファイルのキャッシュ（os/fs/fcache.c）を QEMU で試す: sh tools/test/negcache/run.sh [KERNEL]
# 3 つの種で乱数の操作。同じファイルを Linux でも動かして、試験そのものを確かめる。先に make sdimage
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=c2x -Wall -o "$T/negtest" "$R/tools/test/negcache/negtest.c"; (cd "$T"; ./negtest 2000 5) > /dev/null || { echo "NG: negtest (Linux)"; exit 1; }
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/negcache/negtest.c" "$R/tools/test/negcache/rename.sh" ::/root/test/
python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 300 -- 'cd /root/test; for s in 1 2 3; do run negtest.c 3000 $s; done' 'sh /root/test/rename.sh' > "$T/log" 2>&1 || true
[ "$(grep -ao 'all ok' "$T/log" | wc -l)" = 3 ] || { tail -20 "$T/log"; echo "NG: negcache"; exit 1; }
[ "$(grep -ao "^V=[0-9]" "$T/log" | tr -dc 0-9)" = 1122133434 ] || { tail -20 "$T/log"; echo "NG: rename.sh"; exit 1; }
echo "ok: negcache（3 つの種、日時、フォルダの名前）"
