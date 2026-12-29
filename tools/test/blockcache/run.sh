#!/bin/sh
# 大きなファイルのキャッシュ（os/fs/blockcache.c）を、Linux で乱数の読み書きにかける（GCC の検査付き。約 20 秒）
#   sh tools/test/blockcache/run.sh [種の数]
set -eu
R=$(cd "$(dirname "$0")/../../.." && pwd); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
. "$R/tools/test/power/crashsim/stubs.sh"
for max in 3 40 1024; do        # いっぱいになって使い回すとき、ならないとき
    gcc -std=gnu2x -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w -DBC_MAX=$max -I"$W/inc" -I"$R/build/fatfs" -I"$R/os/fs" \
        -o "$W/t$max" "$W"/fs/*.c "$R/tools/test/blockcache/bctest.c" &
done
wait
# 種・大きさ・サービスのコアが書き出しを進める頻度（bgcard.h。0 はなし）の組
for i in $(seq 1 "${1:-4}"); do for max in 3 40 1024; do for w in 0 2 30; do echo "$W/t$max $i 100000 $w"; done; done; done |
    xargs -P4 -L1 sh -c '"$0" "$@" || exit 255'
