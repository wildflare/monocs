#!/bin/sh
# 実機で、slimcc の出すコードの速さを測る（アプリの実行中の CPU サイクル。百万。3 回の最小）。
#   sh tools/slimcc/appbench.sh [-p N] [-b NAME,...] [KERNEL...]   （リポジトリの一番上で。NOS_HOST などは nos.py と同じ）
# ベンチマーク（tools/slimcc/bench と cc/test-a64/bench の .c）を実機の /root/appbench に送り、カーネルの中の
# コンパイラで run する。コンパイルの分は数えない（perf は run のときアプリの実行中だけを数える）。
#   KERNEL  なし: 今の実機のカーネルで測る（送らない）。あり: 順に送って（試しの起動）、それぞれで測る。
#           前後を比べるときは A B A B と交互に並べる（SD カードの揺れ・起動直後のクロックを除くため）。
#           最後に送ったカーネルが実機に残る。カーネルを送るのは、使っている人の許しを得てから。
#   -p N    コードの置き場所を N 通りにずらして測り、いちばん速い値と遅い値を「min/max」で出す（既定 1 = ずらさない）。
#           ファイルの頭に「.balign 64 と nop を k 個」のアセンブリを置いた版（k = 0..N-1）を作る。分岐の多いコード
#           （vm のようなインタープリタ）は、中身が同じでも置き場所だけで 2 割以上揺れる（2026-12-11。
#           docs/slimcc-codegen.md の 27）。コードの改良の前後は -p 4 以上で、分布で比べる。
#   -b      測るものを選ぶ（例 -b vm,blur）
set -u
cd "$(dirname "$0")/../.."
N="python3 tools/uart/nos.py"
PADS=1
ONLY=
while [ $# -gt 0 ]; do
    case "$1" in
    -p) PADS=$2; shift 2 ;;
    -b) ONLY=$(echo "$2" | tr , ' '); shift 2 ;;
    *) break ;;
    esac
done
W=$(mktemp -d) || exit 1
trap 'rm -rf "$W"' EXIT
NAMES=
for f in tools/slimcc/bench/*.c cc/test-a64/bench/*.c; do
    n=$(basename "$f" .c)
    if [ -n "$ONLY" ]; then
        case " $ONLY " in *" $n "*) ;; *) continue ;; esac
    fi
    NAMES="$NAMES $n"
    cp "$f" "$W/$n.c"
    k=0
    while [ $k -lt "$PADS" ]; do
        if [ "$PADS" -gt 1 ]; then
            { printf '__asm__(".text\\n.balign 64\\n'
              j=0; while [ $j -lt $k ]; do printf 'nop\\n'; j=$((j + 1)); done
              printf '");\n#include "%s.c"\n' "$n"; } > "$W/${n}_p$k.c"
        fi
        k=$((k + 1))
    done
done
[ -n "$NAMES" ] || { echo "appbench: 測るものがありません"; exit 1; }

# 1 つのファイルを 3 回測って、いちばん少ないサイクル（百万）
measure() {
    $N cmd " run /root/appbench/$1.c > /dev/null" > /dev/null 2>&1   # コンパイル（キャッシュに入れる）
    best=
    for i in 1 2 3; do
        c=$($N cmd " perf -e cycles run /root/appbench/$1.c > /dev/null" 2>&1 | grep -i cycles | head -1 | awk '{print $1}' | tr -d ,)
        [ -n "$c" ] || continue
        if [ -z "$best" ] || [ "$c" -lt "$best" ]; then best=$c; fi
    done
    [ -n "$best" ] && echo $((best / 1000000)) || echo "?"
}

run_all() {
    $N cmd ' clock' 2>&1 | grep -i measured | head -1
    $N pushdir "$W" /root/appbench > /dev/null 2>&1 || { echo "appbench: 送れません"; exit 1; }
    line=
    for n in $NAMES; do
        if [ "$PADS" -le 1 ]; then
            line="$line $n=$(measure "$n")"
        else
            lo= hi=
            k=0
            while [ $k -lt "$PADS" ]; do
                v=$(measure "${n}_p$k")
                if [ "$v" != "?" ]; then
                    { [ -z "$lo" ] || [ "$v" -lt "$lo" ]; } && lo=$v
                    { [ -z "$hi" ] || [ "$v" -gt "$hi" ]; } && hi=$v
                fi
                k=$((k + 1))
            done
            line="$line $n=$lo/$hi"
        fi
    done
    echo "$line"
}

if [ $# -eq 0 ]; then
    echo "== (今のカーネル)"
    run_all
fi
for k in "$@"; do
    echo "== $k"
    $N kernel "$k" > /dev/null 2>&1 || { echo "appbench: $k を送れません"; exit 1; }
    sleep 25   # 起動の直後はクロックがそろわないことがある
    run_all
done
