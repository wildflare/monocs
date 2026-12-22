#!/bin/sh
# awk（The One True Awk。third_party/awk）を、Monocs の /usr/bin/awk に入れるフォルダにする（build/awk）。
# third_party/awk は書き換えない。文法（awkgram.y）から bison で awkgram.tab.c・.h を、その表から maketab（Pi 5 の
# cc でコンパイルして動かす）で proctab.c を作り、ほかの .c・.h と一緒に置く（maketab.c は入れない: main を持つ）。
#   sh tools/awk/mkawk.sh [OUT]      （既定 build/awk。bison が要る: sudo apt install bison）
set -eu
cd "$(dirname "$0")/../.."
SRC=third_party/awk
OUT=${1:-build/awk}
command -v bison > /dev/null || { echo "mkawk: bison がありません（sudo apt install bison）" >&2; exit 1; }
TMP=build/awk-gen.$$           # 同時に流しても、ぶつからないように
rm -rf "$OUT" "$TMP"
mkdir -p "$OUT" "$TMP"
cp "$SRC"/awkgram.y "$SRC"/awk.h "$SRC"/proto.h "$SRC"/maketab.c "$TMP"/
# 上流の makefile と同じ（YACC = bison -d）。競合の警告は上流でも出る
(cd "$TMP" && bison -d awkgram.y 2> /dev/null && cc -O2 -o maketab maketab.c && ./maketab awkgram.tab.h > proctab.c)
for f in awk.h proto.h b.c lex.c lib.c main.c parse.c run.c tran.c LICENSE; do
    cp "$SRC/$f" "$OUT/"
done
cp "$TMP"/awkgram.tab.c "$TMP"/awkgram.tab.h "$TMP"/proctab.c "$OUT"/
rm -rf "$TMP"
