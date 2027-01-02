#!/bin/sh
# 実機で、カーネルの中のコンパイラの速さを測る（cc -c -o /dev/null の CPU サイクル。
# ファイルごとに 3 回の最小を足す）。front は構文解析の多いファイル、back は中間表現・アセンブラのファイル。
# 2026-12-22 までの parse.c・codegen.c の数字とは比べられない（ファイルを分けた）。
#   sh tools/slimcc/devbench.sh [KERNEL...]   （既定は標準の build/kslim/kernel8.img。リポジトリの一番上で）
# カーネルを送って再起動し、25 秒待って（起動直後は CPU のクロックがそろわないことがある）から測る。
# 比べるときは、実機の /usr/src/kernel/cc/（a64/ も）が同じであること（nos.py pushdir build/selfsrc /usr/src/kernel で変わる）。
# 最後に送ったカーネルが実機に残る（標準に戻すときは最後に build/kslim/kernel8.img を）。
set -u
cd "$(dirname "$0")/../.."
N="python3 tools/uart/nos.py"
[ $# -eq 0 ] && set -- build/kslim/kernel8.img
for k in "$@"; do
    echo "== $k"
    $N kernel "$k" > /dev/null 2>&1 || { echo "devbench: $k を送れません"; exit 1; }
    sleep 25
    $N cmd ' clock' 2>&1 | grep -i measured | head -1
    for g in "front parse_eval parse_decl parse_init" "back ir_simplify ir_regalloc asm_insn"; do
        name=${g%% *}
        sum=0
        for f in ${g#* }; do
            best=
            for i in 1 2 3; do
                c=$($N cmd " perf -e cycles cc -c -o /dev/null /usr/src/kernel/cc/$f.c" 2>&1 | grep -i cycles | head -1 | awk '{print $1}' | tr -d ,)
                [ -n "$c" ] || continue
                if [ -z "$best" ] || [ "$c" -lt "$best" ]; then best=$c; fi
            done
            [ -n "$best" ] || { echo "devbench: $f.c を測れません"; exit 1; }
            sum=$((sum + best))
        done
        echo "$name $(echo "$sum" | awk '{printf "%.0fM", $1 / 1e6}') cycles"
    done
done
