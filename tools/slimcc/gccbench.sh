#!/bin/sh
# GCC の出したコードを実機で動かして、slimcc と比べる（2026-12-22）。Pi 5 での差は、Cortex-A53 での差と違うことが多い。
#   NOS_HOST=… sh tools/slimcc/gccbench.sh FILE.c...   （リポジトリの一番上で。カーネルは送らない）
# Pi 5 の gcc -O2（ベクトル化なし、Monocs のヘッダー）のアセンブリを、内蔵アセンブラで読める形に直し、C の __asm__ に
# 包んで送る。実機で両方を cc -o し、2 回ずつ動かして、CPU サイクル（百万）の少ないほうを出す。GCC だけが使う関数・命令
# （sincos など）があるものは gcc が 0 になる。ベクトル命令は neon_words.py が数値にして送る。GCCFLAGS="-O3 -ftree-vectorize" も測れる
# ASMSLIM=1 で、slimcc の側は Pi 5 の cc/slimcc の出力を送る（カーネルを入れ替える前に、直したコンパイラの出すコードを測る）
# KEEP=" " で実機の /tmp/gccbench を残す
set -eu
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
N="python3 tools/uart/nos.py"
L=
for f in "$@"; do
    n=$(basename "$f" .c); L="$L $n"; cp "$f" "$W/$n.c"
    gcc -w -O2 -mcpu=cortex-a53 -fno-tree-vectorize -fno-tree-slp-vectorize -fno-pic -fno-pie -fno-stack-protector \
        -fno-asynchronous-unwind-tables -mno-outline-atomics -nostdinc -isystem build/monocs-root/usr/include \
        -isystem cc/slimcc_headers/include -std=gnu23 ${GCCFLAGS:-} -S -o - "$f" |
    python3 tools/slimcc/neon_words.py |
    sed -E 's/^\tb(eq|ne|lt|le|gt|ge|hi|ls|mi|pl|vs|vc)\t/\tb.\1\t/; s/^\tbcc\t/\tb.lo\t/; s/^\tbcs\t/\tb.hs\t/; s/\tuxtw\tx([0-9]+), /\tmov\tw\1, /
            s/^\t\.section\t\.rodata.*/\t.section .rodata/; s/^\t\.section\t\.text[^,]*,.*/\t.text/; /^\t\.(ident|cfi)/d
            /^\t\.section\t\.note/d; /^\t\.(arch|cpu)/d
            s/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$/\\n"/' > "$W/body"
    { echo '__asm__('; cat "$W/body"; echo ');'; } > "$W/${n}_g.c"
    rm "$W/body"
done
[ -z "${ASMSLIM:-}" ] || for n in $L; do ${SLIM:-cc/slimcc} -w -std=gnu23 -S -o "$W/b0" "$W/$n.c"; python3 tools/slimcc/neon_words.py < "$W/b0" > "$W/b"; { echo "__asm__("; sed -E "s/\\\\/\\\\\\\\/g; s/\"/\\\\\"/g; s/^/\"/; s/\$/\\\\n\"/" "$W/b"; echo ");"; } > "$W/$n.c"; rm "$W/b" "$W/b0"; done
$N pushdir "$W" /tmp/gccbench > /dev/null
$N cmd " cd /tmp/gccbench; for x in$L; do cc -o \$x.g \${x}_g.c; cc -o \$x.s0 \$x.c; echo \"== \$x\"; for i in 1 2; do perf -e cycles ./\$x.g 2>&1; done; echo =; for i in 1 2; do perf -e cycles ./\$x.s0 2>&1; done; done${KEEP:-; rm -r /tmp/gccbench}" |
awk '/rror/ { print } /^== / { if (x) p(); x = $2; g = s = w = 0 } /^=$/ { w = 1 }
     /cycles/ { gsub(",", "", $1); v = $1 / 1e6; if (v < 1) next; if (!w) { if (!g || v < g) g = v } else if (!s || v < s) s = v }
     function p() { printf "%-10s gcc %6.0f slimcc %6.0f  x%.2f\n", x, g, s, g ? s / g : 0 } END { p() }'
