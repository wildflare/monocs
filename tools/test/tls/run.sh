#!/bin/sh
# アプリの _Thread_local 変数の試験（tlstest.c・tlsother.c・tlschild.c）を Linux（gcc・glibc）と Monocs で比べる。
#   sh tools/test/tls/run.sh [KERNEL]   （QEMU。既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
#   NOS_HOST=… sh tools/test/tls/run.sh hw   （実機）
# Monocs では cc -o の実行ファイル（tlstest・tlschild）と、run（つないだ結果の覚えを 2 回目に使う）で動かす。
# サービス（tlssvc.c）は _Thread_local を使えない（つなぐときの誤り）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/tls
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O1 -Wall -pthread -o "$T/tlstest" "$D/tlstest.c" "$D/tlsother.c"
gcc -std=gnu2x -O1 -Wall -pthread -o "$T/tlschild" "$D/tlschild.c"
(cd "$T" && ./tlstest > linux.txt)
CMD='cc -o tlstest tlstest.c tlsother.c && cc -o tlschild tlschild.c && ./tlstest > out.txt; run tlschild.c > child.txt; run tlschild.c >> child.txt; svc start tlssvc.c > svc.txt 2>&1; svc stop tlssvc > /dev/null 2>&1'
fail=0
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in tlstest.c tlsother.c tlschild.c tlssvc.c; do $N push "$D/$f" /tmp/tls/$f > /dev/null; done
    $N --timeout 300 cmd "cd /tmp/tls; $CMD" > /dev/null 2>&1 || true
    for f in out child svc; do $N cmd "cat /tmp/tls/$f.txt" | tr -d '\r' > "$T/$f.txt" || true; done
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/tlstest.c" "$D/tlsother.c" "$D/tlschild.c" "$D/tlssvc.c" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
        "keys:cd /root/test; $CMD; echo tls\"\"-done\\r" 'until:tls-done:300' screen > "$T/qemu.log" 2>&1 || true
    for f in out child svc; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || echo "($f.txt がない)"; done
    grep -a "invalid pointer\|exception" "$T/qemu.log" && fail=1
fi
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: tlstest = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: tlstest (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
if diff "$T/child.txt" "$T/child.txt" > /dev/null && [ "$(sort -u "$T/child.txt")" = "child cv 80 thread 78 buf child" ]; then echo "ok: run tlschild.c 2 回"; else echo "DIFF: run tlschild.c"; cat "$T/child.txt"; fail=1; fi
if grep -q "thread-local variables are not supported here" "$T/svc.txt"; then echo "ok: サービスは誤り"; else echo "DIFF: サービス"; cat "$T/svc.txt"; fail=1; fi
exit $fail
