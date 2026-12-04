#!/bin/sh
# bin/fsck.fat.c を Linux でイメージに使い、dosfstools の fsck.fat -n と同じく問題を見つけるか比べる
#   sh tools/test/fsck/test.sh
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -O1 -g -Wall -fsanitize=address,undefined -o "$T/fsck" "$R/bin/fsck.fat.c" 2>/dev/null || { echo "build failed"; exit 1; }
fail=0
mkimg() {   # 大きさ（MB）、クラスタのセクタ数
    rm -f "$T/img"; mkfs.vfat -C -F 32 -s "$2" "$T/img" $(($1 * 1024)) > /dev/null
    head -c 300000 /dev/urandom > "$T/big"; head -c 1000 /dev/urandom > "$T/small"; : > "$T/empty"
    mcopy -i "$T/img" "$T/big" ::/big.bin; mcopy -i "$T/img" "$T/small" ::/a.txt; mcopy -i "$T/img" "$T/small" ::/b.txt
    mcopy -i "$T/img" "$T/empty" ::/empty; mmd -i "$T/img" ::/dir ::/dir/sub ::/a_long_folder_name
    for i in $(seq 1 40); do mcopy -i "$T/img" "$T/small" "::/dir/a long file name number $i.txt"; done
    mcopy -i "$T/img" "$T/big" ::/dir/sub/big2.bin
}
for geo in "64 1" "300 8"; do
    for kind in clean size cross lost fats free dotdot; do
        mkimg $geo
        [ $kind != clean ] && python3 "$R/tools/test/fsck/corrupt.py" "$T/img" $kind
        fsck.fat -n "$T/img" > "$T/d.out" 2>&1; d=$?
        "$T/fsck" -n "$T/img" > "$T/m.out" 2>&1; m=$?
        [ $d -ne 0 ] && d=1
        want=$([ $kind = clean ] && echo 0 || echo 1)
        if [ $d = $want ] && [ $m = $want ] && ! grep -q "ERROR: \(Address\|Undefined\)\|runtime error" "$T/m.out"; then
            echo "ok   $geo $kind: $(grep -v '^note' "$T/m.out" | head -1)"
        else
            echo "NG   $geo $kind: dosfstools $d, ours $m"; cat "$T/m.out"; fail=1
        fi
    done
done
exit $fail
