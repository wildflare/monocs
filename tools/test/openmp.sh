#!/bin/sh
# OpenMP（cc/omp*.c・os/libc/omp.c）を、GCC の -fopenmp（libgomp）と比べる。
#   sh tools/test/openmp.sh [KERNEL]   （既定は標準の slimcc 版 build/kslim/kernel8.img。GCC 版は build/kernel8.img。先に make sdimage）
# 1. Linux: slimcc -fopenmp でコンパイルし、os/libc/omp.c・omp_target.c（MONOCS_OMP_LINUX）とつないだものが、GCC と同じ出力
#    （スレッドの数 1・2・3・既定）
# 2. Monocs（QEMU）: cc -o omptest -fopenmp omptest.c && ./omptest の出力が GCC と同じ（2 回）。target.c（GPU のない QEMU では CPU）も
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/openmp
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -O1 -fopenmp -o "$T/gcc" "$D/omptest.c"
"$T/gcc" > "$T/gcc.txt"
for f in omp omp_target; do
    gcc -std=gnu2x -O1 -c -DMONOCS_OMP_LINUX -pthread -o "$T/$f.o" "$R/os/libc/$f.c"
done
"$R/cc/slimcc" -fopenmp -I "$R/os/api/include" -c -o "$T/slim.o" "$D/omptest.c"
gcc -o "$T/slim" "$T/slim.o" "$T/omp.o" "$T/omp_target.o" -pthread
fail=0
for n in 1 2 3 ""; do
    if [ -n "$n" ]; then export OMP_NUM_THREADS=$n; else unset OMP_NUM_THREADS; fi
    "$T/gcc" > "$T/g.txt"
    timeout 60 "$T/slim" > "$T/s.txt" || true
    if diff "$T/g.txt" "$T/s.txt" > "$T/d"; then echo "ok: Linux slimcc = GCC (threads ${n:-default})"
    else echo "DIFF: Linux threads ${n:-default} (< GCC, > slimcc)"; cat "$T/d"; fail=1; fi
done
# target（Linux には GPU がないので CPU で。GCC と同じ出力）
gcc -O1 -fopenmp -o "$T/tgcc" "$D/target.c" -lm
"$T/tgcc" > "$T/target_gcc.txt"
"$R/cc/slimcc" -fopenmp -I "$R/os/api/include" -c -o "$T/tslim.o" "$D/target.c"
gcc -o "$T/tslim" "$T/tslim.o" "$T/omp.o" "$T/omp_target.o" -pthread -lm
"$T/tslim" > "$T/t.txt"
if diff "$T/target_gcc.txt" "$T/t.txt" > "$T/d"; then echo "ok: Linux slimcc target = GCC"
else echo "DIFF: Linux target (< GCC, > slimcc)"; cat "$T/d"; fail=1; fi
# 可変長配列（中間表現あり・なし）
gcc -O1 -fopenmp -o "$T/vgcc" "$D/vla.c"
"$T/vgcc" > "$T/vla_gcc.txt"
for o in -fslimcc-ir -fno-slimcc-ir; do
    "$R/cc/slimcc" $o -fopenmp -I "$R/os/api/include" -c -o "$T/vslim.o" "$D/vla.c"
    gcc -o "$T/vslim" "$T/vslim.o" "$T/omp.o" "$T/omp_target.o" -pthread
    if "$T/vslim" | diff "$T/vla_gcc.txt" - > "$T/d"; then echo "ok: Linux slimcc vla = GCC ($o)"
    else echo "DIFF: Linux vla $o (< GCC, > slimcc)"; cat "$T/d"; fail=1; fi
done
unset OMP_NUM_THREADS
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/omptest.c" "$D/target.c" "$D/vla.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:cc -o omptest -fopenmp omptest.c && ./omptest > o1.txt; cc -o omptest -fopenmp omptest.c && ./omptest > o2.txt; cc -o target -fopenmp target.c && ./target > t1.txt; cc -o vla -fopenmp vla.c && ./vla > v1.txt; echo done""-1\r' 'until:done-1:600' \
    > "$T/qemu.log" 2>&1 || true
for f in o1 o2; do
    mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || echo "($f.txt がない)"
    if diff "$T/gcc.txt" "$T/$f.txt" > "$T/d"; then echo "ok: Monocs $f = GCC ($(wc -l < "$T/$f.txt") 行)"
    else echo "DIFF: Monocs $f (< GCC, > Monocs)"; cat "$T/d"; fail=1; fi
done
mcopy -n -i "$P" ::/root/test/t1.txt "$T/t1.txt" 2>/dev/null || echo "(t1.txt がない)"
if diff "$T/target_gcc.txt" "$T/t1.txt" > "$T/d"; then echo "ok: Monocs target = GCC ($(wc -l < "$T/t1.txt") 行。QEMU に GPU はなく CPU で)"
else echo "DIFF: Monocs target (< GCC, > Monocs)"; cat "$T/d"; fail=1; fi
mcopy -n -i "$P" ::/root/test/v1.txt "$T/v1.txt" 2>/dev/null || echo "(v1.txt がない)"
if diff "$T/vla_gcc.txt" "$T/v1.txt" > "$T/d"; then echo "ok: Monocs vla = GCC"; else echo "DIFF: Monocs vla (< GCC, > Monocs)"; cat "$T/d"; fail=1; fi
grep -a "invalid pointer\|does not stop\|exception" "$T/qemu.log" && fail=1
[ -n "${KEEP:-}" ] && cp -r "$T" "$KEEP"
exit $fail
