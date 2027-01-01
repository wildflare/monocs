#!/bin/sh
# C23 の数学関数（os/libc/math23.c）を、glibc と mpmath（sudo apt install python3-mpmath）の値と比べる。約 20 秒（Pi 5）
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
N="roundeven nextup nextdown fmaximum fminimum fmaximum_num fminimum_num fmaximum_mag fminimum_mag fmaximum_mag_num fminimum_mag_num llogb fromfp fromfpx ufromfp ufromfpx logp1 exp2m1 exp10m1 log2p1 log10p1 rsqrt pown powr rootn compoundn sinpi cospi tanpi asinpi acospi atanpi atan2pi canonicalize totalorder totalordermag getpayload setpayload setpayloadsig"
M="fadd fsub fmul fdiv fsqrt ffma faddl fsubl fmull fdivl fsqrtl ffmal daddl dsubl dmull ddivl dsqrtl dfmal"
for n in $N; do for s in "" f l; do M="$M $n$s"; done; done
for n in $M; do echo "#undef $n"; echo "#define $n my_$n"; done > "$T/math23_names.h"
for n in $M; do echo "#undef $n"; done > "$T/math23_undef.h"
gcc -std=gnu2x -O2 -ffp-contract=off -fno-builtin -frounding-math -w -I"$T" -o "$T/t" "$R/tools/libc/test_math23.c" -lm
# 3 つの部分は互いに関係ないので、同時に
"$T/t" > "$T/1" 2>&1 & a=$!
"$T/t" exact > "$T/2" 2>&1 & b=$!
"$T/t" dump | python3 "$R/tools/libc/test_math23.py" > "$T/3" 2>&1 & c=$!
r=0
wait $a || r=1
wait $b || r=1
wait $c || r=1
cat "$T/1" "$T/2" "$T/3"
exit $r
