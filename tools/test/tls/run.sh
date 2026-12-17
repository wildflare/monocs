#!/bin/sh
# アプリの _Thread_local 変数の試験（tlstest.c・tlsother.c・tlschild.c）を Linux（gcc・glibc）と Monocs で比べる。
#   sh tools/test/tls/run.sh [KERNEL]   （QEMU。既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
#   NOS_HOST=… sh tools/test/tls/run.sh hw   （実機）
# Monocs では cc -o の実行ファイル（tlstest・tlschild）と、run（つないだ結果の覚えを 2 回目に使う）で動かす。
# サービス（tlssvc.c・tlssvc2.c。2026-12-18 から使える）: 2 つを同時に動かし、止めて始め直す
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/tls
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O1 -Wall -pthread -o "$T/tlstest" "$D/tlstest.c" "$D/tlsother.c"
gcc -std=gnu2x -O1 -Wall -pthread -o "$T/tlschild" "$D/tlschild.c"
(cd "$T" && ./tlstest > linux.txt)
CMD='cc -o tlstest tlstest.c tlsother.c && cc -o tlschild tlschild.c && ./tlstest > out.txt; run tlschild.c > child.txt; run tlschild.c >> child.txt; rm -f svc.txt; svc start tlssvc.c $PWD_/svc.txt; svc start tlssvc2.c $PWD_/svc.txt; sleep 1; svc stop tlssvc; svc start tlssvc.c $PWD_/svc.txt; sleep 1; svc stop tlssvc; svc stop tlssvc2'
fail=0
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in tlstest.c tlsother.c tlschild.c tlssvc.c tlssvc2.c; do $N push "$D/$f" /tmp/tls/$f > /dev/null; done
    $N --timeout 300 cmd "cd /tmp/tls; $(echo "$CMD" | sed "s|\$PWD_|/tmp/tls|g")" > /dev/null 2>&1 || true
    for f in out child svc; do $N cmd "cat /tmp/tls/$f.txt" | tr -d '\r' > "$T/$f.txt" || true; done
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/tlstest.c" "$D/tlsother.c" "$D/tlschild.c" "$D/tlssvc.c" "$D/tlssvc2.c" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
        "keys:cd /root/test; $(echo "$CMD" | sed "s|\$PWD_|/root/test|g"); echo tls\"\"-done\\r" 'until:tls-done:300' screen > "$T/qemu.log" 2>&1 || true
    for f in out child svc; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || echo "($f.txt がない)"; done
    grep -a "invalid pointer\|exception" "$T/qemu.log" && fail=1
fi
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: tlstest = Linux ($(wc -l < "$T/linux.txt") 行)"; else echo "DIFF: tlstest (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
if diff "$T/child.txt" "$T/child.txt" > /dev/null && [ "$(sort -u "$T/child.txt")" = "child cv 80 thread 78 buf child" ]; then echo "ok: run tlschild.c 2 回"; else echo "DIFF: run tlschild.c"; cat "$T/child.txt"; fail=1; fi
printf '%s\n' 'start 100 svc 0 0.5' 'start 200 svc 0 1' 'stop 1 ok svc1' 'start 100 svc 0 0.5' 'stop 1 ok svc1' \
    'stop 2 ok svc2' > "$T/svc_want.txt"
if diff "$T/svc_want.txt" "$T/svc.txt" > "$T/d"; then echo "ok: サービスの _Thread_local（2 つ同時、始め直し）"
else echo "DIFF: サービスの _Thread_local (< want, > Monocs)"; cat "$T/d"; fail=1; fi
exit $fail
