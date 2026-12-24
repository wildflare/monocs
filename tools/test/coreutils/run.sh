#!/bin/sh
# Monocs に付いてくるコマンド（bin/*.c）を、Pi 5 の gcc でコンパイルして GNU（・iputils・procps など）の本物と比べる。
#   sh tools/test/coreutils/run.sh [NAME...]     （NAME を省くと cases/*.txt の全部）
# cases/NAME.txt の 1 行が 1 つの試験（bash の 1 行。# で始まる行と空の行は飛ばす）。作業用のフォルダ（中身は
# fixture.sh が作る）で、PATH の先頭に「本物」か「自分のもの」を置いて動かし、標準出力と終了の値を比べる
# （標準エラーは比べない。文の細かい違いを許す）。ロケールは C.UTF-8（Monocs と同じ）。
# Linux と Monocs の違い（FAT の並び順など）がそのまま出る試験は書かない（並べてから比べるなど）
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/coreutils
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/mine" "$T/work"
export LC_ALL=C.UTF-8 TZ=UTC
# 自分のもの: bin/NAME.c か bin/NAME/ の .c
names=${*:-$(ls "$D/cases" | sed -n 's/\.txt$//p')}
for n in $names; do
    # awk は third_party の The One True Awk（tools/awk/mkawk.sh が作るフォルダ）。本物は Pi 5 の awk（mawk）
    if [ "$n" = awk ]; then
        sh "$R/tools/awk/mkawk.sh" "$T/awksrc" && gcc -O2 -w -o "$T/mine/awk" "$T"/awksrc/*.c -lm || { echo "BUILD FAILED: awk"; exit 1; }
        continue
    fi
    # grep は third_party の FreeBSD のもの（正規表現は os/libc）。本物は Pi 5 の GNU grep
    if [ "$n" = grep ]; then
        sh "$R/tools/grep/mkgrep.sh" -linux "$T/mine/grep" || { echo "BUILD FAILED: grep"; exit 1; }
        continue
    fi
    src="$R/bin/$n.c"
    [ -d "$R/bin/$n" ] && src="$R/bin/$n/*.c"
    # shellcheck disable=SC2086
    if ! gcc -std=c2x -O1 -Wall -Wextra -Werror -I"$D/shim" -o "$T/mine/$n" $src -lm 2> "$T/cc.log"; then
        echo "BUILD FAILED: $n"; cat "$T/cc.log"; exit 1
    fi
done
pass=0 fail=0
for n in $names; do
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in ''|'#'*) continue ;; esac
        # NAME.expect があれば、本物の代わりにそれと比べる（Pi 5 に本物がないもの: xxd。1 行目の試験の出力、次の行…と、
        # 試験ごとに「=== 行」で区切って書く）
        exp="$D/cases/$n.expect"
        for who in real mine; do
            if [ $who = real ] && [ -f "$exp" ]; then
                WANT="$line" awk 'BEGIN{p=0} /^=== /{p=(substr($0,5)==ENVIRON["WANT"]); next} p' "$exp" > "$T/real.out"
                continue
            fi
            rm -rf "$T/work"; mkdir "$T/work"
            (cd "$T/work" && sh "$D/fixture.sh")
            if [ $who = mine ]; then P="$T/mine:$PATH"; else P="$PATH"; fi
            (cd "$T/work" && PATH="$P" timeout 20 bash -c "$line" > "$T/$who.out" 2> "$T/$who.err" < /dev/null; echo "exit $?" >> "$T/$who.out")
        done
        if cmp -s "$T/real.out" "$T/mine.out"; then
            pass=$((pass + 1))
        else
            fail=$((fail + 1))
            echo "DIFF [$n]: $line"
            diff "$T/real.out" "$T/mine.out" | head -20
        fi
    done < "$D/cases/$n.txt"
done
echo "coreutils: $pass ok, $fail diff"
[ $fail = 0 ]
