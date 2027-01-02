#!/bin/sh
# 今の slimcc と、git の版 REF（既定 HEAD）の slimcc で、リポジトリの .c の出力が 1 バイトも変わらないかを比べる。
# 出力を変えないはずの変更（コンパイラの中を速くする、ファイルを分けるなど）のときに使う。約 2,200 通り、4 並列で 30 秒。
#   sh tools/slimcc/cmp_s.sh [REF]       （リポジトリの一番上で。先に make -C cc slimcc、続けて make -C cc slimcc-monocs）
# 1 つの .c につき 4 通り: -S（ライブラリ用）、-g -c、Monocs 向けの -c、中間表現を使わない -S。どちらの版でも
# コンパイルできないもの（ヘッダーが足りないなど）は数えない
if [ "${1:-}" = --one ]; then
    f=$2; b=$(basename "$f"); cd "$CMP_T/src/$(dirname "$f")" || exit 1
    W=$(mktemp -d -p "$CMP_T")
    one() {     # 名前 前 今 引数
        k=$1 o=$2 w=$3; shift 3
        "$CMP_R/cc/$o" "$@" -o "$W/a" "$b" > /dev/null 2>&1; ra=$?
        "$CMP_R/cc/$w" "$@" -o "$W/b" "$b" > /dev/null 2>&1; rb=$?
        [ $ra = $rb ] || { echo "DIFF $f $k: exit $ra $rb"; return; }
        [ $ra = 0 ] || return
        cmp -s "$W/a" "$W/b" && echo "ok" || echo "DIFF $f $k"
    }
    F="-I$CMP_T/src/cc -I$CMP_T/src/cc/test -w"
    M="-nostdinc -isystem $CMP_R/cc/slimcc_headers/include -I$CMP_R/os/api/include -isystem $CMP_R/build/picolibc-install/include
       -I$CMP_R/build/fatfs -I$CMP_R/third_party/lwip/src/include -I$CMP_R/os/net/port -I$CMP_R/os/arch/aarch64
       -I$CMP_R/os/board/rpi3 -I$CMP_R/os/board -I$CMP_T/src/cc -w"
    one S .slimcc_ref slimcc $F -DSLIMCC_LIBRARY -S
    one g .slimcc_ref slimcc $F -g -c
    one noir .slimcc_ref slimcc $F -fno-slimcc-ir -S
    one monocs .slimcc_refm slimcc-monocs $M -std=gnu23 -c
    rm -r "$W"
    exit 0
fi
set -u
cd "$(dirname "$0")/../.."
REF=${1:-HEAD}
CMP_R=$PWD
CMP_T=$(mktemp -d)
export CMP_R CMP_T
trap 'rm -rf "$CMP_T"; rm -f cc/.slimcc_ref cc/.slimcc_refm' EXIT
mkdir "$CMP_T/src"
git archive "$REF" cc os lib bin services samples tools/slimcc/bench tools/test | tar -x -C "$CMP_T/src"
for t in slimcc slimcc-monocs; do
    make -s -j4 -C "$CMP_T/src/cc" $t > /dev/null 2>&1 || { echo "cmp_s: $REF の $t を作れません"; exit 1; }
done
# 組み込みのヘッダーを探すので、cc/ に置いて動かす
cp "$CMP_T/src/cc/slimcc" cc/.slimcc_ref
cp "$CMP_T/src/cc/slimcc-monocs" cc/.slimcc_refm
# macro.c は __TIME__ を使うので、秒が変わると違う
(cd "$CMP_T/src" && find . -name '*.c' ! -name macro.c ! -path '*/diag/*' ! -path '*/leak/*') |
    xargs -P4 -n1 sh "$CMP_R/tools/slimcc/cmp_s.sh" --one > "$CMP_T/out" 2>&1
n=$(grep -c '^ok' "$CMP_T/out")
if grep -v '^ok' "$CMP_T/out" | head -20 | grep .; then echo "cmp_s: NG"; exit 1; fi
[ "$n" -gt 1000 ] || { echo "cmp_s: 比べた数が少なすぎます（$n）"; exit 1; }
echo "cmp_s: all $n same（$REF と）"
