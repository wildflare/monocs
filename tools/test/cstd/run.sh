#!/bin/sh
# C の規格・POSIX の関数の抜けを埋めたもの（cstd.c: math.h・fenv.h・uchar.h・pthread_cleanup_push・semaphore.h・pathconf など）が Linux と
# 同じか。あわせて、アプリが変えた丸めの向きと pthread のキーが、次のアプリに残らないこと
#   sh tools/test/cstd/run.sh [KERNEL|hw]   （既定は標準の slimcc 版を QEMU で。先に make sdimage。hw は NOS_HOST の実機）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/cstd; K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -O1 -fno-builtin -frounding-math -pthread -o "$T/cstd" "$D/cstd.c" -lm
(cd "$T"; { ./cstd; ./cstd env; ./cstd wide; echo keys 80; } > linux.txt)
cat > "$T/t.sh" <<'S'
cc -o cstd cstd.c
./cstd; ./cstd env; ./cstd wide
n=0; while [ $n -lt 80 ] && ./cstd key; do n=$((n+1)); done; echo keys $n
S
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in "$D/cstd.c" "$T/t.sh"; do $N push "$f" "/tmp/cstd/$(basename "$f")" > /dev/null; done
    $N --timeout 120 cmd 'cd /tmp/cstd; sh t.sh 2>&1' | tr -d '\r' > "$T/out.txt" || true
else
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/cstd.c" "$T/t.sh" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' \
        'keys:cd /root/test; sh t.sh > out.txt 2>&1; echo cstd""-ok\r' 'until:cstd-ok:200' > "$T/log" 2>&1 || true
    mcopy -n -i "$P" ::/root/test/out.txt "$T/"
fi
if diff -a "$T/linux.txt" "$T/out.txt"; then echo "ok: cstd = Linux ($(wc -l < "$T/linux.txt") 行)"
else echo "DIFF: cstd (< Linux, > Monocs)"; exit 1; fi
