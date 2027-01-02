#!/bin/sh
# 2027-01-01〜02 に足した、C の規格と POSIX の小さな関数（c23.c の頭）と <tgmath.h>・<stdbit.h> が Linux と同じか
#   sh tools/test/c23/run.sh [KERNEL|hw]   （既定は標準の slimcc 版を QEMU で。先に make sdimage。hw は NOS_HOST の実機）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/c23; K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O1 -fno-builtin -pthread -o "$T/c23" "$D/c23.c" -lm
for p in tgmath stdbit; do gcc -std=gnu2x -O1 -fno-builtin -o "$T/$p" "$D/$p.c" -lm; done
cat > "$T/t.sh" <<'S'
./c23; echo "status $?"
./c23 quick; echo "status $?"
./c23 self; echo "status $?"
./tgmath; echo "status $?"
./stdbit; echo "status $?"
S
(cd "$T"; cat t.sh - > m.sh <<'S'
timeout 30 run async.c; echo "status $?"
run tgmath23.c; echo "status $?"
S
)
(cd "$T"; sh t.sh > linux.txt 2>&1; printf "async 150 1\nstatus 0\ntgmath23 141 0\nstatus 0\n" >> linux.txt)
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in "$D"/*.c "$T/m.sh"; do $N push "$f" "/tmp/c23/$(basename "$f")" > /dev/null; done
    $N --timeout 120 cmd 'cd /tmp/c23; for p in c23 tgmath stdbit; do cc -o $p $p.c; done; timeout 60 sh m.sh 2>&1' | tr -d '\r' > "$T/out.txt" || true
else
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D"/*.c "$T/m.sh" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' \
        'keys:cd /root/test; for p in c23 tgmath stdbit; do cc -o $p $p.c; done; timeout 90 sh m.sh > out.txt 2>&1; echo c23""-ok\r' 'until:c23-ok:200' > "$T/log" 2>&1 || true
    mcopy -n -i "$P" ::/root/test/out.txt "$T/" || tail -30 "$T/log"
fi
if diff -a "$T/linux.txt" "$T/out.txt"; then echo "ok: c23 = Linux ($(wc -l < "$T/linux.txt") 行)"
else echo "DIFF: c23 (< Linux, > Monocs)"; exit 1; fi
