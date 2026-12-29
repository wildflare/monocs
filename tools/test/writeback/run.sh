#!/bin/sh
# 書き出しをサービスのコアが進める間の、並行した読み書き（QEMU）。終わった後の FAT と、次の起動での中身も見る
#   sh tools/test/writeback/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
one() {     # 種 サービス（なしなら、前の形の書き出し）
    cp "$R/build/sdcard.img" "$T/$1.img"; P="$T/$1.img@@1048576"
    mmd -i "$P" ::/root/test; mcopy -i "$P" "$R/tools/test/writeback/wbtest.c" ::/root/test/
    [ "$2" ] || { : > "$T/none$1"; mcopy -o -i "$P" "$T/none$1" ::/etc/services.txt; }
    timeout 100 python3 "$R/tools/test/qdrive.py" "$K" "$T/$1.img" 90 -- "run /root/test/wbtest.c /root/w run 15 $1" 'mem' > "$T/$1.a" 2>&1
    dd if="$T/$1.img" of="$T/$1.p" bs=1M skip=1 status=none
    fsck.vfat -n "$T/$1.p" > "$T/$1.f" 2>&1 || { echo "NG $1: fsck"; cat "$T/$1.f"; }
    timeout 60 python3 "$R/tools/test/qdrive.py" "$K" "$T/$1.img" 50 -- "run /root/test/wbtest.c /root/w check" > "$T/$1.b" 2>&1
    if grep -q "^run: 0 bad" "$T/$1.a" && grep -q "^check: 120 files, 0 bad" "$T/$1.b" && ! grep -q "NG" "$T/$1.f"; then
        echo "ok $1 ${2:-サービスなし}: $(grep -a operations "$T/$1.a" | tr -d '\r')"
    else echo "NG $1"; tail -n 8 "$T/$1.a" "$T/$1.b"; fi
}
{ one 1 svc & one 2 svc & one 3 "" & wait; } | tee "$T/out"
! grep -q NG "$T/out"
