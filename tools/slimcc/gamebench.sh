#!/bin/sh
# DOOM・Quake の計算だけ（doom -timedemo demo1・quake +timedemo demo2）で、コンパイラの出すコードを関数ごとに比べる（2026-12-27）。
# ふつうの大きさの C のプログラムの物差し。DOOM は整数と大域変数、Quake は小数と大きなデータが多い。実機のカーネル（の中のコンパイラ）は入れ替えなくてよい: Pi 5 で作ったアセンブリを C の __asm__ に包んで送る。
#   NOS_HOST=… [GAME=quake] sh tools/slimcc/gamebench.sh gcc new=cc/slimcc-monocs old=/tmp/slimcc-monocs-old
# 先に sh tools/port/doom.sh・quake.sh（build/port/doom-monocs などを作る）。ゲームのデータは実機の /root/apps のもの。1 つにつき約 1 分。
# アプリのコンパイル（run・名前）だけの違いは出ないので、ふつうに動かした時間とも比べる。
# 出るのは、関数ごとの CPU サイクル（百万。perf record の数え方）。GCC の版は、内蔵アセンブラにない命令を使うファイル（NOGCC）だけ
# slimcc で作り、アセンブラが持たない形（section anchors・表引きの switch）も切ってある
set -eu
G0=${GAME:-doom}; D=build/port/$G0-monocs; N="python3 tools/uart/nos.py"
NOGCC=" sha1 v_video dg_doom dg_term q_main q_sound gameterm termscreen termsixel termkeys "
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
case $G0 in
doom) ARGS="-iwad /root/apps/doom/freedoom1.wad -timedemo demo1" ;;
quake) ARGS="+timedemo demo2" ;;
esac
FL=$(grep -v '^-I\|^-O' $D/compile_flags.txt | tr '\n' ' ')
mkdir "$W/lim"       # Monocs の limits.h は GCC では読めないので、数だけのもの
{ echo '#pragma once'; for x in SCHAR_MAX SCHAR_MIN UCHAR_MAX SHRT_MAX SHRT_MIN USHRT_MAX INT_MAX INT_MIN UINT_MAX LONG_MAX LONG_MIN ULONG_MAX CHAR_BIT
  do echo "#define $x ($(echo "#include <limits.h>
$x" | gcc -E -P - | tail -n 1))"; done; echo '#define CHAR_MIN 0
#define CHAR_MAX 255
#define PATH_MAX 1024'; } > "$W/lim/limits.h"
wrap() { sed 's/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$/\\n"/; 1s/^/__asm__(\n/; $s/$/\n);/'; }
by_gcc() {
    gcc -w $FL -I$D -O2 -mcpu=cortex-a53 -fno-tree-vectorize -fno-tree-slp-vectorize -fno-pic -fno-pie -fno-jump-tables -fno-section-anchors \
        -fno-ipa-icf -fno-stack-protector -fno-asynchronous-unwind-tables -mno-outline-atomics -nostdinc -isystem "$W/lim" \
        -isystem cc/slimcc_headers/include -isystem build/monocs-root/usr/include -D_POSIX_THREADS=1 -D_POSIX_MONOTONIC_CLOCK=200112L \
        -DFD_SETSIZE=1024 -S -o - "$1" | python3 tools/slimcc/neon_words.py |
    sed -E 's/^\tb(eq|ne|lt|le|gt|ge|hi|ls|mi|pl|vs|vc)\t/\tb.\1\t/; s/^\tbcc\t/\tb.lo\t/; s/^\tbcs\t/\tb.hs\t/; s/\tuxtw\tx([0-9]+), /\tmov\tw\1, /
            s/^\t\.section\t\.rodata.*/\t.section .rodata/; s/^\t\.section\t\.text[^,]*,.*/\t.text/; /^\t\.(ident|cfi)/d
            /^\t\.section\t\.note/d; /^\t\.(arch|cpu)/d' | wrap > "$2"
}
by_slimcc() { MONOCS_SLIMCC="$3" python3 tools/port/monocs-cc $FL -I$D -S -o "$2.s" "$1"; python3 tools/slimcc/neon_words.py < "$2.s" | wrap > "$2"; rm "$2.s"; }
names=
for v in "$@"; do
    n=${v%%=*}; cc=${v#*=}; names="$names $n"; G=$W/$n; mkdir "$G"; cp $D/*.h "$G/"; cp $D/compile_flags.txt "$G/"
    for f in $D/*.c; do
        b=$(basename "$f" .c)
        if [ "$n" != gcc ]; then by_slimcc "$f" "$G/$b.c" "$cc"
        else case "$NOGCC" in *" $b "*) cp "$f" "$G/" ;; *) by_gcc "$f" "$G/$b.c" ;; esac; fi
    done
    $N pushdir "$G" "/tmp/db_$n" > /dev/null
    $N cmd " cd /tmp; run -n db_$n 2>&1 | grep rror; QUAKEDIR=/root/apps/quake perf record -e cycles -p 500000 -n 300 run db_$n $ARGS > db_$n.txt 2>&1; cat db_$n.txt; rm -r db_$n db_$n.txt" > "$W/$n.txt"
done
python3 - "$W" $names <<'P'
import re, sys
W, names = sys.argv[1], sys.argv[2:]
T = {}
for n in names:
    s = open(f"{W}/{n}.txt").read()
    m = re.search(r"timed \d+ gametics.*|\d+ frames.*fps", s); print(n, m.group(0) if m else s[-400:])
    for c, k, f in re.findall(r"^ +[\d.]+% +(\d+) +(app|kernel) +(\S+)", s, re.M):
        T.setdefault(f + (" [kernel]" if k == "kernel" else ""), {})[n] = int(c) / 2
R = sorted(T.items(), key=lambda t: -max(t[1].values()))
print("%-26s" % "M cycles" + "".join("%9s" % n for n in names))
game = {n: sum(v.get(n, 0) for f, v in T.items() if "[kernel]" not in f) for n in names}
print("%-26s" % "(all of the game)" + "".join("%9.0f" % game[n] for n in names))
for f, v in R[:32]:
    print("%-26s" % f + "".join("%9.0f" % v.get(n, 0) for n in names))
P
