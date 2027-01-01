#!/bin/sh
# 検証一式（QEMU だけで行う。実機は hwcheck.sh）。リポジトリの一番上で:  sh tools/test/verify.sh [quick]
#
#   0. board_check.sh（kernel などが番地・アセンブリを持たない。docs/board.md）
#   1. make cc-test（slimcc-a64 のテスト一式）
#   2. picolibc を slimcc でビルドし直し、変わったかを表示（コード生成を変えたときは変わってよい。
#      変わったら 6 の libctest の一致で確かめる）
#   3. make kernel-slimcc、make ld-test（slimld と GNU ld の一致）
#   4. セルフホスト: QEMU の Monocs（標準の slimcc 版のカーネル）で buildlibc.c・build.c を動かし、
#      できた libc.a・kernel8.img が Linux 上のビルドと一致するか。さらに slimcc 版の 2 世代目
#   5. （quick でなければ）libctest（printf・strtod・数学関数など 2133 行）の出力が、GCC 版の picolibc の
#      出力（tools/picolibc/libctest.expect）と一致するか
#   6. （quick でなければ）ベンチマーク（cc/test-a64/bench.sh）
# quick: 4 の buildlibc.c と 5・6 を飛ばす（カーネルだけを変えたとき。約 5 分）
# GCC=1: 比べる用の GCC 版のカーネル（build/kernel8.img）も作り、4 のセルフホストと 5 の libctest を GCC 版でも
#   流す（libctest.expect を GCC 版の出力と比べ直す）。2026-12-15 から、ふだんは標準の slimcc 版だけ
#   （docs/simplify.md の B6）。リリースの前と、GCC 版で確かめたいときに使う
# 1 つでもうまくいかなければ、最後に NG と出して、終了の値は 1
if [ -z "${VERIFY_INNER:-}" ]; then
    L=$(mktemp); trap 'rm -f "$L"' EXIT
    VERIFY_INNER=1 sh "$0" "$@" 2>&1 | tee "$L"
    if grep -vE '^(gcc|slimcc): same ' "$L" | grep -qE 'FAIL|  NG|DIFF|CHANGED|exit=[1-9]|failed|differ( |$)|TIMEOUT|undefined|\berror\b' || ! grep -q 'gen2: IDENTICAL' "$L"; then
        echo "verify: NG"; exit 1
    fi
    echo "verify: ok"; exit 0
fi
set -u
cd "$(dirname "$0")/../.."
Q=${1:-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
QD="python3 tools/test/qdrive.py"
part() { echo "$T/$1@@$((2048 * 512))"; }

G=${GCC:-0}
KERNELS=slim:build/kslim/kernel8.img
if [ "$G" = 1 ]; then
    make all kernel-gcc 2>&1 | grep -E '\berror\b'
    KERNELS="gcc:build/kernel8.img $KERNELS"
else
    make all 2>&1 | grep -E '\berror\b'
fi
sh tools/test/board_check.sh     # ハードウェアに頼る部分が os/arch・os/board だけにあるか（docs/board.md）
make cc-test > "$T/cctest.log" 2>&1; echo "cc-test exit=$?"
grep -E 'すべて成功|  NG|FAIL' "$T/cctest.log" | head -5

if [ "$Q" != quick ]; then
    cp build/picolibc-slimcc/libc.a "$T/libc_before.a"
    make picolibc-slimcc > "$T/pl.log" 2>&1; echo "picolibc-slimcc exit=$?"
    cmp -s "$T/libc_before.a" build/picolibc-slimcc/libc.a && echo "picolibc: unchanged" || echo "picolibc: CHANGED（libctest で確かめる）"
fi

make kernel-slimcc > "$T/ks.log" 2>&1; echo "kernel-slimcc exit=$?"
make ld-test 2>&1 | grep -E 'same|differ|rror'
make sdimage-self 2>&1 | tail -1

for k in $KERNELS; do
    n=${k%%:*}; kk=${k#*:}
    cp build/sdcard-self.img "$T/v_$n.img"
    if [ "$Q" = quick ]; then
        $QD "$kk" "$T/v_$n.img" 3000 -- 'cc -o /tmp/hello /usr/share/samples/hello.c' '/tmp/hello' 'cd /usr/src/kernel' 'cc -o build-kernel build.c' './build-kernel' 'cd /' 2>&1 |
            grep -aE 'Hello|done \(|failed|\*\*\* exception|TIMEOUT|undefined'
    else
        $QD "$kk" "$T/v_$n.img" 3000 -- 'cc -o /tmp/hello /usr/share/samples/hello.c' '/tmp/hello' 'cd /usr/src/kernel' 'cc -o buildlibc buildlibc.c' './buildlibc' 'cc -o build-kernel build.c' './build-kernel' 'cd /' 2>&1 |
            grep -aE 'Hello|done \(|failed|\*\*\* exception|TIMEOUT|undefined'
        mcopy -o -i "$(part v_$n.img)" ::/usr/src/kernel/build/picolibc-slimcc/libc.a "$T/v_$n.libc" &&
            cmp -s "$T/v_$n.libc" build/picolibc-slimcc/libc.a && echo "$n: libc IDENTICAL" || echo "$n: libc DIFF"
    fi
    mcopy -o -i "$(part v_$n.img)" ::/usr/src/kernel/build/kslim/kernel8.img "$T/v_$n.out" &&
        cmp -s "$T/v_$n.out" build/kslim/kernel8.img && echo "$n: kernel IDENTICAL" || echo "$n: kernel DIFF"
done
cp build/sdcard-self.img "$T/g2.img"
$QD "$T/v_slim.out" "$T/g2.img" -- 'cd /usr/src/kernel' 'cc -o build-kernel build.c' './build-kernel' 2>&1 | grep -aE 'done \(|failed'
mcopy -o -i "$(part g2.img)" ::/usr/src/kernel/build/kslim/kernel8.img "$T/g2.out" &&
    cmp -s "$T/g2.out" build/kslim/kernel8.img && echo "gen2: IDENTICAL" || echo "gen2: DIFF"

if [ "$Q" != quick ]; then
    make sdimage > /dev/null 2>&1
    for k in $KERNELS; do
        n=${k%%:*}; kk=${k#*:}
        cp build/sdcard.img "$T/lt_$n.img"
        mcopy -i "$(part lt_$n.img)" tools/picolibc/libctest.c ::/libctest.c
        $QD "$kk" "$T/lt_$n.img" 600 -- 'cc -o /libctest /libctest.c' '/libctest' 2>&1 | tr -d '\r' | sed -n '/\/> \/libctest$/,$p' > "$T/lt_$n.out"
    done
    for k in $KERNELS; do
        n=${k%%:*}
        if grep -E 'lines, hash' "$T/lt_$n.out" | cmp -s - tools/picolibc/libctest.expect; then
            echo "libctest $n: IDENTICAL（$(tail -1 tools/picolibc/libctest.expect)）"
        else
            echo "libctest $n: DIFF"; grep -E 'lines, hash' "$T/lt_$n.out" | diff - tools/picolibc/libctest.expect | head
        fi
    done
    (cd cc && sh test-a64/bench.sh 2>&1 | tail -5)
fi
