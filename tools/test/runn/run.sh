#!/bin/sh
# run -n（動かさずに、コンパイルしてつなぐところまで。2026-12-27 からオプションも）: 動かないこと、終了の値、
# 結果が run と同じキャッシュに残ること、make からも使えること
#   sh tools/test/runn/run.sh [KERNEL]     （既定は標準の slimcc 版を QEMU で。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/runn
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test ::/root/test/mk 2>/dev/null || true
cat > "$T/p.c" <<'C'
#include <stdio.h>
#include <omp.h>
#include <monocs_gpio.h>
int main(int argc, char **argv) { printf("ran %d %d %s\n", N, gpio_pin_ok(17), argc > 1 ? argv[1] : "-"); return 3; }
C
echo 'int main(void) { return nothing(); }' > "$T/bad.c"
echo 'int main(void) { return 4; }' > "$T/m.c"
printf 'prog: m.c\n\t$(CC) -o prog m.c\n' > "$T/Makefile"
cat > "$T/t.sh" <<'S'
cd /root/test
n() { cache | sed 's/.* used, //'; }
n > /dev/null      # sed 自身のコンパイルを、先に済ませておく
run -n -DN=7 -fopenmp -lgpio p.c; echo "opts $?"; a=$(n)
run -DN=7 -fopenmp -lgpio p.c x; echo "run $?"; [ "$a" = "$(n)" ] && echo "from the cache"
run -n -DN=7 -fopenmp -lgpio p.c; echo "again $?"
run -n p.c > /dev/null 2>&1; echo "no opts $?"
run -n bad.c > /dev/null 2>&1; echo "bad $?"
run -n none.c > /dev/null 2>&1; echo "none $?"
run -n -; echo "stdin $?"
run -n -g -DN=1 -fopenmp -lgpio p; echo "name $?"
run -n; echo "usage $?"
make -C mk; ./mk/prog; echo "make $?"
S
mcopy -i "$P" "$T/p.c" "$T/bad.c" "$T/t.sh" ::/root/test/; mcopy -i "$P" "$T/m.c" "$T/Makefile" ::/root/test/mk/
python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:sh /root/test/t.sh > /root/test/out.txt 2>&1; sync; echo runn""-ok\r' 'until:runn-ok:120' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/"
tr -d '\r' < "$T/out.txt" | sed 's/^usage: run.*/usage: run/' > "$T/got"
[ -n "${UPDATE:-}" ] && cp "$T/got" "$D/expect.txt"
diff "$D/expect.txt" "$T/got" && echo "ok: run -n" || { echo "NG: run -n"; exit 1; }
