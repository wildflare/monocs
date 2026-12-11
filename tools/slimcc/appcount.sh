#!/bin/sh
# Pi 5 で、slimcc の出すコードの命令の数を GCC -O2 と比べる（百万命令。perf stat の instructions:u）。
#   sh tools/slimcc/appcount.sh [SLIMCC...]   （既定は cc/slimcc。リポジトリの一番上で）
# ベンチマークは tools/slimcc/bench と cc/test-a64/bench の .c。出力が GCC 版と違えば知らせる（nbody は
# 積和演算で最後の桁が変わるので比べない）。Pi 5（A76）の命令の数は目安で、速さは実機（A53）で
# tools/slimcc/appbench.sh で測る（命令が減っても実機で速くならないことがよくある）。
set -u
cd "$(dirname "$0")/../.."
[ $# -eq 0 ] && set -- cc/slimcc
W=$(mktemp -d) || exit 1
trap 'rm -rf "$W"' EXIT
SRCS="tools/slimcc/bench/*.c cc/test-a64/bench/*.c"
printf '%-10s' gcc
for f in $SRCS; do
    n=$(basename "$f" .c)
    gcc -O2 -w -o "$W/$n.g" "$f" -lm || { echo "appcount: gcc で $f をコンパイルできません"; exit 1; }
    i=$(perf stat -x, -e instructions:u "$W/$n.g" 2>&1 > "$W/$n.gout" | cut -d, -f1)
    printf ' %s %d' "$n" $((i / 1000000))
done
echo
for sl in "$@"; do
    sl=$(readlink -f "$sl")
    printf '%-10s' "$(basename "$(dirname "$sl")")/$(basename "$sl")" | cut -c1-10 | tr -d '\n'
    for f in $SRCS; do
        n=$(basename "$f" .c)
        if ! "$sl" -std=gnu23 -o "$W/$n.t" "$f" -lm 2> /dev/null; then
            printf ' %s FAIL' "$n"
            continue
        fi
        i=$(perf stat -x, -e instructions:u "$W/$n.t" 2>&1 > "$W/$n.tout" | cut -d, -f1)
        printf ' %s %d' "$n" $((i / 1000000))
        [ "$n" = nbody ] || cmp -s "$W/$n.gout" "$W/$n.tout" || printf '(OUTPUT DIFF)'
    done
    echo
done
