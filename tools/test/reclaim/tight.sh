#!/bin/sh
# コンパイルの途中でメモリが足りなくなったら、キャッシュを捨てて続けるか（QEMU。先に make sdimage。2026-12-29 まで out of memory）。
# サービスにカーネル用のヒープを抱えさせ、残り LEFT MB でコンパイルする
#   sh tools/test/reclaim/tight.sh [KERNEL]
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"; mmd -i "$P" ::/root/test 2>/dev/null
# 数十 MB を使ってコンパイルするソース（小さな関数を 300 個）。キャッシュは、ライブラリのソースを読んでためる
awk 'BEGIN { for (k = 0; k < 300; k++) { printf "int f%d(int *a, int n) { int s = 0;\n", k; for (i = 0; i < 20; i++) printf "if (a[%d] > n) s += a[%d] * %d; else a[%d] = s ^ n;\n", i, i + 1, i + 3, i; print "return s; }" } print "int main(void) { return 0; }" }' > "$T/huge.c"
mcopy -i "$P" "$R/tools/test/reclaim/tight.c" "$T/huge.c" ::/root/test/ || exit 1
timeout 100 python3 "$R/tools/test/qdrive.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 90 -- 'cd /root/test' 'run -n huge.c; cache clear /root/test/huge.c' \
    'cat /usr/lib/*/src/*.c /usr/lib/*/*.c > /dev/null' "svc start /root/test/tight.c ${LEFT:-16}" 'mem | head -6' 'run -n huge.c && echo tight""-ok' 'dmesg | tail -4' 2>&1 | sed 's/\x1b\[K//g; s/\r//g' > "$T/log"
if grep -aq "tight-ok$" "$T/log" && grep -aq "memory: dropped" "$T/log"; then echo "ok: tight"; else echo "NG: tight"; tail -45 "$T/log"; exit 1; fi
