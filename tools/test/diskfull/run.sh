#!/bin/sh
# SD カードがいっぱいのとき、書けなかったことが伝わるか（QEMU）。先に make sdimage
#   sh tools/test/diskfull/run.sh [update]     expect.txt と比べる（update: 書き直す。中身は読んで確かめる）
T=$(cd "$(dirname "$0")" && pwd) R=$(cd "$(dirname "$0")/../../.." && pwd)
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cp "$R/build/sdcard.img" "$W/sd.img"
P="$W/sd.img@@1048576"
mmd -i "$P" ::/root/test
mcopy -i "$P" "$T/full.c" "$T/t.sh" ::/root/test/
# 混んでいるときは TMO を延ばす（1 つだけなら約 33 秒）
TMO=${TMO:-300}; timeout $((TMO + 20)) python3 "$R/tools/test/qdrive.py" "${KERNEL:-$R/build/kslim/kernel8.img}" "$W/sd.img" "$TMO" -- 'sh /root/test/t.sh' > "$W/log" 2>&1
tr -d '\r' < "$W/log" | sed 's/.*\x1b\[K//' | sed -n '/^START$/,/^old$/p' > "$W/out"
[ "$1" = update ] && cp "$W/out" "$T/expect.txt"
dd if="$W/sd.img" of="$W/p.img" bs=1M skip=1 status=none
fsck.vfat -n "$W/p.img" > "$W/fsck" 2>&1 || { echo "FAIL  fsck"; cat "$W/fsck"; exit 1; }
if [ -s "$W/out" ] && diff "$T/expect.txt" "$W/out"; then echo "ok    a full card is reported"; else echo "FAIL  (log below)"; tail -5 "$W/log"; exit 1; fi
