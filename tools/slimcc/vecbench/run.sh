#!/bin/sh
# 配列のループ 25 種類を実機で測る: slimcc、GCC（ベクトル化なし）、GCC（ベクトル化あり）。1 要素あたりのサイクル（1000MHz）
#   NOS_HOST=… sh tools/slimcc/vecbench/run.sh
# GCC のコードは Pi 5 で作り、機械語（.inst）のまま C の __asm__ に包んで送る（wrap.py。内蔵アセンブラが知らない命令があるため）
set -eu
cd "$(dirname "$0")"
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir "$W/dev"
one() {
    p=$1; shift
    printf '#define PRE(x) %s_##x\n#include "%s/k.h"\n' "$p" "$PWD" > "$W/$p.c"
    gcc -O2 -mcpu=cortex-a53 -fno-pic -fno-pie "$@" -std=gnu23 -c -o "$W/$p.o" "$W/$p.c"
    python3 wrap.py "$W/$p.o" "$W/dev/k_$p.c"
}
one g -fno-tree-vectorize -fno-tree-slp-vectorize
one v -O3 -fno-tree-slp-vectorize -mpc-relative-literal-loads   # 定数の表も .text に（再配置をなくす）
printf '#define PRE(x) s_##x\n#include "k.h"\n' > "$W/dev/k_s.c"
cp main.c k.h "$W/dev/"
N="python3 ../../uart/nos.py"
$N pushdir "$W/dev" /tmp/vecbench > /dev/null
$N cmd ' cd /tmp/vecbench; cc -o v main.c k_s.c k_g.c k_v.c && ./v; cd /; rm -r /tmp/vecbench'
