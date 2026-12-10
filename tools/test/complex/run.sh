#!/bin/sh
# _Complex の試験を Linux（gcc・glibc・libgcc）と Monocs で比べる（2026-12-11）。
#   sh tools/test/complex/run.sh [KERNEL]   （QEMU。既定は標準の slimcc 版 build/kslim/kernel8.img。先に make sdimage）
#   NOS_HOST=… sh tools/test/complex/run.sh hw   （実機）
#   - cxtest.c（cc/test-a64/gccmatch/complex.c）: 演算・inf と NaN・変換・定数・可変長引数（ビットまで同じ）
#   - cxops.c: * / を 20 万回ずつ計算した結果の指紋（slimcc 版のカーネルは cc/rt/complex.c、GCC 版は libgcc）
#   - abi_main.c と abi_lib.c: 引数・戻り値・可変長引数・構造体の中
#   - cmath.c: <complex.h> の関数（picolibc と glibc。有効数字 10 桁・float は 6 桁）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/complex
X=$R/cc/test-a64/complex
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/cc/test-a64/gccmatch/complex.c" "$T/cxtest.c"
cp "$D/cxops.c" "$D/cmath.c" "$X/abi_main.c" "$X/abi_lib.c" "$T/"
(cd "$T" && gcc -w -o cxtest cxtest.c && ./cxtest > cxtest.linux &&
 gcc -O1 -o cxops cxops.c && ./cxops > cxops.linux &&
 gcc -o abi abi_main.c abi_lib.c && ./abi > abi.linux &&
 gcc -o cmath cmath.c -lm && ./cmath > cmath.linux)
CMD='cc -o cxtest cxtest.c && ./cxtest > cxtest.out; cc -o cxops cxops.c && ./cxops > cxops.out; cc -o abi abi_main.c abi_lib.c && ./abi > abi.out; run cmath.c > cmath.out'
OUTS="cxtest cxops abi cmath"
fail=0
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in cxtest.c cxops.c cmath.c abi_main.c abi_lib.c; do $N push "$T/$f" /tmp/cx/$f > /dev/null; done
    $N --timeout 300 cmd "cd /tmp/cx; $CMD" > /dev/null 2>&1 || true
    for f in $OUTS; do $N cmd "cat /tmp/cx/$f.out" | tr -d '\r' > "$T/$f.out" || true; done
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$T/cxtest.c" "$T/cxops.c" "$T/cmath.c" "$T/abi_main.c" "$T/abi_lib.c" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
        "keys:cd /root/test; $CMD; echo cx\"\"-done\\r" 'until:cx-done:300' screen > "$T/qemu.log" 2>&1 || true
    for f in $OUTS; do mcopy -n -i "$P" ::/root/test/$f.out "$T/$f.out" 2>/dev/null || echo "($f.out がない)"; done
    grep -a "error\|exception" "$T/qemu.log" && fail=1
fi
for f in $OUTS; do
    if [ -s "$T/$f.out" ] && diff "$T/$f.linux" "$T/$f.out" > "$T/d"; then
        echo "ok: $f = Linux ($(wc -l < "$T/$f.linux") 行)"
    else
        echo "DIFF: $f (< Linux, > Monocs)"; cat "$T/d"; fail=1
    fi
done
exit $fail
