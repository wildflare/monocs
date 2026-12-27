#!/bin/sh
# perf -s（サービスのコアも測る。os/arch/aarch64/pmu.c の pmu_service_sync）: サービスの関数が名前付きで出るか。
# -s がなければ出ないか、サービスがその後も動くか、サービスがないときに断り書きが出るか
#   sh tools/test/perfsvc/run.sh [KERNEL|hw]    （QEMU は先に make sdimage。hw は実機。NOS_HOST）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/perfsvc
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
Q='svc start spin.c; echo A; perf record -s -e cycles -p 100000 run app.c 2>&1; echo B; perf record -e cycles -p 100000 run app.c 2>&1; echo C
perf -s -e inst run app.c 2>&1; echo D; for i in 1 2 3 4 5; do perf record -s -g -e cycles -p 50000 run app.c > /dev/null 2>&1 || echo B""AD; done; perf record -s -n 3 -e cycles -p 100000 sleep 1 2>&1; echo E; svc; svc stop spin'
if [ "$1" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in app.c spin.c; do $N push "$D/$f" /tmp/$f > /dev/null; done
    $N --timeout 90 cmd "cd /tmp; $(echo "$Q" | tr '\n' ';')" > "$T/out"
else
    K=${1:-$R/build/kslim/kernel8.img}
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/app.c" "$D/spin.c" ::/root/test/
    mcopy -o -i "$P" "$(dirname "$K")/kernel8.sym" ::/boot/
    python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 120 -- "cd /root/test; $(echo "$Q" | tr '\n' ';')" > "$T/out" 2>&1 || true
fi
tr -d '\r' < "$T/out" | python3 "$D/check.py" "$1" || { cat "$T/out"; exit 1; }
