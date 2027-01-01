#!/bin/sh
# 誤りを直す cfix・最適化の違いを調べる optcheck・速くした所を知らせる run -fopt-info（2027-01-01）
#   sh tools/test/ccheck/run.sh [KERNEL]     （既定は標準の slimcc 版を QEMU で。先に make sdimage）
# 先に Linux で、cfix を slimcc と、optcheck を GCC と試す（検査付き）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/ccheck
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
bad=0
cmp_out() { diff "$D/$1.expect" "$T/$1.got" && echo "ok: $1" || { echo "NG: $1"; bad=1; }; }
keep() { [ -z "${UPDATE:-}" ] || cp "$T/$1.got" "$D/$1.expect"; cmp_out "$1"; }

for p in cfix optcheck; do
    gcc -std=gnu23 -Wall -Wextra -O1 -fsanitize=address,undefined -o "$T/$p" "$R/bin/$p.c"
done
(   set +e; cd "$T"; export ASAN_OPTIONS=detect_leaks=0 LC_ALL=C
    cp "$D"/*.c .; export CC="$R/cc/slimcc"
    ./cfix -n bad.c; echo "n $?"; cmp -s bad.c "$D/bad.c" && echo "not written"
    ./cfix bad.c; echo "fix $?"; cmp -s bad.c.orig "$D/bad.c" && echo "kept"; cat bad.c
    ./cfix bad.c; echo "again $?"
    ./cfix brace.c 2>&1; echo "brace $?"; [ ! -e brace.c.orig ] && echo "not written"
    ls -a | grep -c '^.cfix-' || true
    export CC="gcc -mcpu=cortex-a53"
    for f in same alias fma; do ./optcheck $f.c < /dev/null; echo "$f $?"; done
    ls /tmp | grep -c "^optcheck-" || true
) > "$T/linux.got" 2>&1 || true
keep linux

cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
cat > "$T/t.sh" <<'S'
cd /root/test
cfix -n bad.c; echo "n $?"
cfix bad.c; echo "fix $?"; run bad.c
cfix brace.c; echo "brace $?"
run -n loops.c; run -fopt-info loops.c > /dev/null; echo "info $?"
run -fopt-info-vec-missed loops.c 2>&1 > /dev/null | head -n 2
cc -c -fopt-info-inline -o /tmp/l.o loops.c
run -n -fopt-info-all /usr/share/samples/primes.c
run -n -fopt-info-all -lgpio /usr/share/samples/gpio_blink.c 2>&1 | grep -cE '^/usr/(lib|include)/'
for f in same alias fma; do optcheck $f.c; echo "$f $?"; done
echo 5 | optcheck stdin.c a "b c"; echo "stdin $?"
optcheck none.c > /dev/null 2>&1; echo "none $?"
run -fnonsense same.c; echo "unknown $?"
ls -a | grep -c '^.cfix-'
S
mcopy -i "$P" "$D"/*.c "$R/cc/test-a64/optinfo/loops.c" "$T/t.sh" ::/root/test/
python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:sh /root/test/t.sh > /root/test/out.txt 2>&1; sync; echo cche""ck-ok\r' 'until:ccheck-ok:150' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/" || { tail -20 "$T/log"; exit 1; }
tr -d '\r' < "$T/out.txt" > "$T/monocs.got"
keep monocs
exit $bad
