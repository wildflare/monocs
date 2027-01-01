#!/bin/sh
# slimcc-a64 のテスト。cc/ で実行する: sh test-a64/run.sh
#   1〜5: フロントエンド（AArch64 向けの型・マクロ・構文解析）
#   6〜9: コード生成（test/ の実行、Cortex-A53 での実行、GCC との呼び出し規約の互換性、
#         自分自身のコンパイル）
#   10:   内蔵アセンブラ（GNU as とバイト単位で一致すること）
#   11:   内蔵アセンブラが書き出す ELF の .o（GNU as の .o と中身が一致すること）
#   12:   libslimcc（メモリ上でのコンパイル・リンク・実行。2 回ずつコンパイルして出力の一致も確かめる）
# 6〜9 は既定の内蔵アセンブラで行う（外部の as を使わない）
set -u

CC=./slimcc
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
status=0

ok()   { echo "  OK   $1"; }
ng()   { echo "  FAIL $1"; status=1; }

echo "1. 型のレイアウト（GCC が生成した layout.c）"
gcc -std=gnu23 -o "$TMP/gen_layout" test-a64/gen_layout.c && "$TMP/gen_layout" > "$TMP/layout.c"
if cmp -s "$TMP/layout.c" test-a64/layout.c; then ok "layout.c は最新"; else ng "layout.c が古い（gen_layout.c から作り直す）"; fi
gcc -std=gnu23 -fsyntax-only test-a64/layout.c && ok "gcc" || ng "gcc"
$CC -std=gnu23 -fsyntax-only test-a64/layout.c && ok "slimcc-a64" || ng "slimcc-a64"

echo "2. glibc（aarch64）のヘッダー"
for std in "" -std=c11 -std=c23; do
    $CC $std -fsyntax-only test-a64/headers.c && ok "headers.c ${std:-既定}" || ng "headers.c ${std:-既定}"
done

echo "3. 予定義マクロ"
$CC -dM -E - </dev/null > "$TMP/macros"
for m in __aarch64__ __ARM_ARCH __ARM_PCS_AAPCS64 __CHAR_UNSIGNED__; do
    grep -q "^#define $m " "$TMP/macros" && ok "$m" || ng "$m がない"
done
for m in __x86_64__ __amd64__; do
    grep -q "^#define $m " "$TMP/macros" && ng "$m がある" || ok "$m なし"
done
grep -q '^#define __WCHAR_TYPE__ unsigned int$' "$TMP/macros" && ok "__WCHAR_TYPE__" || ng "__WCHAR_TYPE__"

echo "4. test/*.c の構文解析（-fsyntax-only）"
expected=$(awk '$2 == "syntax" { print $1 }' test-a64/x86_assumptions.txt)
expected_all=$(awk '/^test\// { print $1 }' test-a64/x86_assumptions.txt)
pass=0
for f in test/*.c; do
    if $CC -fsyntax-only -Itest/ --tmpflagstdgnu2y "$f" >"$TMP/out" 2>&1; then
        pass=$((pass + 1))
        echo "$expected" | grep -qx "$f" && ng "$f が通るようになった（x86_assumptions.txt から外す）"
    elif echo "$expected" | grep -qx "$f"; then
        :
    else
        ng "$f"
        head -4 "$TMP/out" | sed 's/^/       /'
    fi
done
ok "$pass 本が通過（x86 前提の $(echo "$expected" | grep -c .) 本を除く）"

echo "5. slimcc-a64 自身のソース"
for f in *.c; do
    $CC -fsyntax-only "$f" || ng "$f"
done
ok "自身のソースを解析できる"

echo "6. test/*.c をコンパイルして実行"
gcc -o "$TMP/common.o" -c test/host/common.c
pass=0
for f in test/*.c; do
    b=$(basename "$f" .c)
    if $CC "$f" -Itest/ --tmpflagstdgnu2y -pthread "$TMP/common.o" -o "$TMP/$b.exe" >"$TMP/out" 2>&1 &&
       timeout 30 "$TMP/$b.exe" >"$TMP/out" 2>&1; then
        pass=$((pass + 1))
        echo "$expected_all" | grep -qx "$f" && ng "$f が通るようになった（x86_assumptions.txt から外す）"
    elif echo "$expected_all" | grep -qx "$f"; then
        rm -f "$TMP/$b.exe"
    else
        ng "$f"
        tail -2 "$TMP/out" | cut -c1-200 | sed 's/^/       /'
        rm -f "$TMP/$b.exe"
    fi
done
ok "$pass 本が通過（x86 前提の $(echo "$expected_all" | grep -c .) 本を除く）"

echo "7. Cortex-A53（qemu-aarch64 -cpu cortex-a53）での実行と、LSE 命令がないこと"
if command -v qemu-aarch64 >/dev/null; then
    n=0
    for exe in "$TMP"/*.exe; do
        timeout 120 qemu-aarch64 -cpu cortex-a53 -L / "$exe" >/dev/null 2>&1 || ng "qemu: $(basename "$exe")"
        n=$((n + 1))
    done
    ok "$n 本を Cortex-A53 で実行"
else
    ng "qemu-aarch64 がない（sudo apt install qemu-user）"
fi
lse=0
for f in test/*.c; do
    $CC -S -Itest/ --tmpflagstdgnu2y -o "$TMP/out.s" "$f" 2>/dev/null || continue
    if grep -qE '^\s*(ldadd|ldclr|ldeor|ldset|ldsmax|ldsmin|ldumax|ldumin|swp|cas|casp)[albh]*\s' "$TMP/out.s"; then
        ng "$f に LSE 命令がある"
        lse=1
    fi
done
[ $lse -eq 0 ] && ok "LSE 命令なし"

echo "8. GCC との呼び出し規約の互換性（test-a64/abi_gen.py、両方向）"
for seed in 1 2 3; do
    python3 test-a64/abi_gen.py "$TMP" $seed 300
    for pair in "$CC gcc" "gcc $CC"; do
        set -- $pair
        if $1 -c -o "$TMP/caller.o" "$TMP/caller.c" && $2 -c -o "$TMP/callee.o" "$TMP/callee.c" &&
           gcc -o "$TMP/abi" "$TMP/caller.o" "$TMP/callee.o" && "$TMP/abi" >"$TMP/out"; then
            ok "種 $seed、呼び出し側 $(basename $1)、呼ばれる側 $(basename $2): $(tail -1 "$TMP/out")"
        else
            ng "種 $seed、呼び出し側 $(basename $1)、呼ばれる側 $(basename $2)"
            tail -5 "$TMP/out" | sed 's/^/       /'
        fi
    done
done

echo "8b. ループの変形（反転・展開・LICM・命令の並べ替え。test-a64/loop_gen.py）が GCC と同じ結果"
for seed in 1 2 3 4; do
    python3 test-a64/loop_gen.py "$TMP/loop.c" $seed 300
    gcc -O1 -w -o "$TMP/loop_gcc" "$TMP/loop.c" && "$TMP/loop_gcc" >"$TMP/loop_gcc.out"
    for fl in "" "-fno-unroll-loops -fno-schedule-insns2"; do
        if $CC $fl -o "$TMP/loop_slim" "$TMP/loop.c" && "$TMP/loop_slim" >"$TMP/loop_slim.out" &&
           cmp -s "$TMP/loop_gcc.out" "$TMP/loop_slim.out"; then
            ok "種 $seed ${fl:-（既定）}: $(wc -l < "$TMP/loop_gcc.out") 行"
        else
            ng "種 $seed ${fl:-（既定）}"
            diff "$TMP/loop_gcc.out" "$TMP/loop_slim.out" | head -5 | sed 's/^/       /'
        fi
    done
done

echo "8d. switch の振り分け（case が多いときの二分探索。test-a64/switch_gen.py）が GCC と同じ結果"
for seed in 1 2 3 4; do
    python3 test-a64/switch_gen.py "$TMP/sw.c" $seed 300
    if gcc -w -o "$TMP/sw_gcc" "$TMP/sw.c" && "$TMP/sw_gcc" >"$TMP/sw_gcc.out" &&
       $CC -w -o "$TMP/sw_slim" "$TMP/sw.c" && "$TMP/sw_slim" >"$TMP/sw_slim.out" &&
       cmp -s "$TMP/sw_gcc.out" "$TMP/sw_slim.out"; then
        ok "種 $seed: $(wc -l < "$TMP/sw_gcc.out") 行"
    else
        ng "種 $seed"
        diff "$TMP/sw_gcc.out" "$TMP/sw_slim.out" | head -5 | sed 's/^/       /'
    fi
done

echo "8e. if 変換（値を選ぶ小さな分岐を csel に。test-a64/select_gen.py）が GCC と同じ結果"
for seed in 1 2 3 4; do
    python3 test-a64/select_gen.py "$TMP/sel.c" $seed 300
    if gcc -w -o "$TMP/sel_gcc" "$TMP/sel.c" && "$TMP/sel_gcc" >"$TMP/sel_gcc.out" &&
       $CC -w -o "$TMP/sel_slim" "$TMP/sel.c" && "$TMP/sel_slim" >"$TMP/sel_slim.out" &&
       cmp -s "$TMP/sel_gcc.out" "$TMP/sel_slim.out"; then
        ok "種 $seed: $(wc -l < "$TMP/sel_gcc.out") 行"
    else
        ng "種 $seed"
        diff "$TMP/sel_gcc.out" "$TMP/sel_slim.out" | head -5 | sed 's/^/       /'
    fi
done

echo "8f. 比べを続ける形（a && b を ccmp に。test-a64/ccmp_gen.py）が GCC と同じ結果"
for seed in 1 2 3 4; do
    python3 test-a64/ccmp_gen.py "$TMP/ccmp.c" $seed 300
    if gcc -w -o "$TMP/ccmp_gcc" "$TMP/ccmp.c" && "$TMP/ccmp_gcc" >"$TMP/ccmp_gcc.out" &&
       $CC -w -o "$TMP/ccmp_slim" "$TMP/ccmp.c" && "$TMP/ccmp_slim" >"$TMP/ccmp_slim.out" &&
       cmp -s "$TMP/ccmp_gcc.out" "$TMP/ccmp_slim.out"; then
        ok "種 $seed: $(wc -l < "$TMP/ccmp_gcc.out") 行"
    else
        ng "種 $seed"
        diff "$TMP/ccmp_gcc.out" "$TMP/ccmp_slim.out" | head -5 | sed 's/^/       /'
    fi
done

echo "8j. 定数の割り算・余り（掛け算とずらしに）、ror、madd・msub（test-a64/div_gen.py）が本物の割り算・GCC と同じ結果"
for s in 1 2; do
    python3 test-a64/div_gen.py $s > "$TMP/dv$s.c"
    ( gcc -O1 -fwrapv -w -o "$TMP/dv_g$s" "$TMP/dv$s.c" && "$TMP/dv_g$s" > "$TMP/dv_g$s.out" ) &
    ( $CC -o "$TMP/dv_s$s" "$TMP/dv$s.c" && "$TMP/dv_s$s" > "$TMP/dv_s$s.out" ) &
done
wait
for s in 1 2; do
    if [ -s "$TMP/dv_g$s.out" ] && cmp -s "$TMP/dv_g$s.out" "$TMP/dv_s$s.out"; then
        ok "種 $s: $(cat "$TMP/dv_s$s.out")"
    else
        ng "種 $s"
        head -5 "$TMP/dv_s$s.out" | sed 's/^/       /'
    fi
done

echo "8k. 分岐の合流（ほかからも来る空の腕の if 変換、合流の読み出しを前へ。test-a64/merge_gen.py）が GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    python3 test-a64/merge_gen.py $s > "$TMP/mg$s.c"
    ( gcc -O1 -w -o "$TMP/mg_g$s" "$TMP/mg$s.c" && "$TMP/mg_g$s" > "$TMP/mg_g$s.out" ) &
    ( $CC -o "$TMP/mg_s$s" "$TMP/mg$s.c" && "$TMP/mg_s$s" > "$TMP/mg_s$s.out" ) &
    [ $((s % 2)) -eq 0 ] && wait
done
for s in 1 2 3 4 5 6 7 8; do
    if [ -s "$TMP/mg_g$s.out" ] && cmp -s "$TMP/mg_g$s.out" "$TMP/mg_s$s.out"; then
        ok "種 $s: $(wc -l < "$TMP/mg_s$s.out") 行"
    else
        ng "種 $s"
        diff "$TMP/mg_g$s.out" "$TMP/mg_s$s.out" | head -4 | sed 's/^/       /'
    fi
done

echo "8l. 浮動小数点の引数・戻り値と小さなフレーム（test-a64/fpcall_gen.py）が GCC と同じ結果（GCC の .o と混ぜても）"
fpcall() {    # 種
    d="$TMP/fc$1"; mkdir -p "$d"
    for p in 0 1 main; do python3 test-a64/fpcall_gen.py "$1" $p > "$d/$p.c"; done
    for p in 0 1 main; do gcc -O1 -w -ffp-contract=off -c -o "$d/g$p.o" "$d/$p.c" || return; done
    for p in 0 1; do $CC -w -ffp-contract=off -c -o "$d/s$p.o" "$d/$p.c" || return; done
    gcc -o "$d/g" "$d/g0.o" "$d/g1.o" "$d/gmain.o" -lm && "$d/g" > "$d/g.out" || return
    for m in "s0 s1" "s0 g1" "g0 s1"; do
        set -- $m
        gcc -o "$d/x" "$d/$1.o" "$d/$2.o" "$d/gmain.o" -lm && "$d/x" > "$d/x.out" && cmp -s "$d/g.out" "$d/x.out" || return
    done
    echo ok > "$d/ok"
}
for s in 1 2 3 4 5 6 7 8 9 10 11 12; do
    fpcall $s &
    [ $((s % 4)) -eq 0 ] && wait
done
for s in 1 2 3 4 5 6 7 8 9 10 11 12; do
    if [ -f "$TMP/fc$s/ok" ]; then ok "種 $s: $(wc -l < "$TMP/fc$s/g.out") 行 × 3 通り"; else ng "種 $s"; fi
done

echo "8n. ループのベクトル化（test-a64/vec_gen.py。n の付いた種は 1・2 バイトの要素の vec_narrow.py、c は if などの vec_cond.py、s は飛び飛びの並びの vec_stride.py、k は内側にループのある vec_nest.py）: GCC と、ベクトル化しないときと同じ結果"
vec() {    # 種 生成するもの
    d="$TMP/vec$1"; mkdir -p "$d"; f="-w -fno-strict-aliasing"
    python3 "test-a64/$2.py" "${1#[ncsk]}" > "$d/v.c"
    gcc -O1 $f -fwrapv -ffp-contract=off -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC $f -ffp-contract=off -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC $f -o "$d/a" "$d/v.c" && "$d/a" > "$d/a.out" || return         # 積和にまとめる形
    $CC $f -fno-tree-vectorize -o "$d/b" "$d/v.c" && "$d/b" > "$d/b.out" && cmp -s "$d/a.out" "$d/b.out" || return
    $CC $f -S -o - "$d/v.c" | awk '/^"f[0-9]+":/ { f = $1 } /ldr q|str q|ld[234] / { v[f] = 1 } END { for (x in v) n++; print n + 0 }' > "$d/n"
    [ "$(cat "$d/n")" -ge 40 ] && echo ok > "$d/ok"
}
for s in 1 2 3; do
    vec $s vec_gen &
    vec n$s vec_narrow &
    [ $s -eq 2 ] && wait
done
for s in 1 2 3; do
    vec c$s vec_cond &
done
wait
for s in 1 2 3; do
    vec s$s vec_stride &
    vec k$s vec_nest &
    [ $s -eq 2 ] && wait
done
wait
for s in 1 2 3 n1 n2 n3 c1 c2 c3 s1 s2 s3 k1 k2 k3; do
    if [ -f "$TMP/vec$s/ok" ]; then ok "種 $s: 120 個の関数（ベクトルにしたもの $(cat "$TMP/vec$s/n")）"; else ng "種 $s"; fi
done

echo "8o. 浮動小数点の式と読み書きの混ざったループ（test-a64/fp_gen.py。丸めモードを変える呼び出しも）: GCC の -O0、並べ替えをしないときと同じ結果"
fpgen() {
    d="$TMP/fp$1"; mkdir -p "$d"; f="-w -fno-strict-aliasing -ffp-contract=off"
    python3 test-a64/fp_gen.py "$1" > "$d/v.c"
    gcc -O0 -frounding-math $f -o "$d/g" "$d/v.c" -lm && "$d/g" > "$d/g.out" || return
    $CC $f -o "$d/s" "$d/v.c" -lm && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC $f -fno-schedule-insns2 -o "$d/n" "$d/v.c" -lm && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4 5 6 7 8; do
    fpgen $s &
    [ $s -eq 4 ] && wait
done
wait
for s in 1 2 3 4 5 6 7 8; do
    if [ -f "$TMP/fp$s/ok" ]; then ok "種 $s: 60 個の関数"; else ng "種 $s"; fi
done

echo "8q. 構造体の複合リテラルの代入 *p = (T){...}（test-a64/lit_gen.py）: GCC と、並べ替えをしないときと同じ結果"
litgen() {
    d="$TMP/lit$1"; mkdir -p "$d"
    python3 test-a64/lit_gen.py "$1" > "$d/v.c"
    gcc -O0 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    litgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/lit$s/ok" ]; then ok "種 $s: 60 個の関数"; else ng "種 $s"; fi
done

echo "8r. 条件がメモリを読むループ・入れ子の if・csinc など（test-a64/scan_gen.py）: GCC と、並べ替えをしないときと同じ結果"
scangen() {
    d="$TMP/scan$1"; mkdir -p "$d"
    python3 test-a64/scan_gen.py "$1" > "$d/v.c"
    gcc -O1 -fwrapv -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    scangen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/scan$s/ok" ]; then ok "種 $s: 120 個の関数"; else ng "種 $s"; fi
done

echo "8s. 回数の決まった小さなループを全部開く（test-a64/full_gen.py）: GCC と、開かないときと同じ結果"
fullgen() {
    d="$TMP/full$1"; mkdir -p "$d"
    python3 test-a64/full_gen.py "$1" > "$d/v.c"
    gcc -O1 -fwrapv -ffp-contract=off -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -ffp-contract=off -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -ffp-contract=off -fno-unroll-loops -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    fullgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/full$s/ok" ]; then ok "種 $s: 100 個の関数"; else ng "種 $s"; fi
done

echo "8t. ループの外に出す浮動小数点の計算・1.0 の掛け算・1 か所だけの展開（test-a64/licm_fp.c）: GCC と同じ（例外の印・丸めモードも）"
f="-w -ffp-contract=off"
if gcc -O0 -frounding-math $f -o "$TMP/lf_g" test-a64/licm_fp.c -lm && "$TMP/lf_g" > "$TMP/lf_g.out" &&
   $CC $f -o "$TMP/lf_s" test-a64/licm_fp.c -lm && "$TMP/lf_s" > "$TMP/lf_s.out" && cmp -s "$TMP/lf_g.out" "$TMP/lf_s.out"; then
    ok "licm_fp"
else
    ng "licm_fp"
fi

echo "8u. ずらした添字・反転した入力・値の入れ替わるループ（test-a64/offset_gen.py）: GCC と、並べ替えをしないときと同じ結果"
offgen() {
    d="$TMP/off$1"; mkdir -p "$d"
    python3 test-a64/offset_gen.py "$1" > "$d/v.c"
    gcc -O1 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    offgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/off$s/ok" ]; then ok "種 $s: 100 個の関数"; else ng "種 $s"; fi
done

echo "8v. ループを挟んだ読み直し・足したばかりの添字で読む条件（test-a64/reload_gen.py）: GCC と、並べ替えをしないときと同じ結果"
relgen() {
    d="$TMP/rel$1"; mkdir -p "$d"
    python3 test-a64/reload_gen.py "$1" > "$d/v.c"
    gcc -O1 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    relgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/rel$s/ok" ]; then ok "種 $s: 100 個の関数"; else ng "種 $s"; fi
done

echo "8w. 定数で割りながら回るループ・続けて割る計算（test-a64/digit_gen.py）: GCC と、並べ替えをしないときと同じ結果"
diggen() {
    d="$TMP/dig$1"; mkdir -p "$d"
    python3 test-a64/digit_gen.py "$1" > "$d/v.c"
    gcc -O1 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    diggen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/dig$s/ok" ]; then ok "種 $s: 100 個の関数"; else ng "種 $s"; fi
done

echo "8x. if の後の小数の計算を前に寄せる・ブロックをつなぐ（test-a64/join_gen.py）: GCC と、並べ替えをしないときと同じ結果"
joingen() {
    d="$TMP/join$1"; mkdir -p "$d"
    python3 test-a64/join_gen.py "$1" > "$d/v.c"
    gcc -O1 -ffp-contract=off -w -o "$d/g" "$d/v.c" -lm && "$d/g" > "$d/g.out" || return
    $CC -w -ffp-contract=off -o "$d/s" "$d/v.c" -lm && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -ffp-contract=off -fno-schedule-insns2 -o "$d/n" "$d/v.c" -lm && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    joingen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/join$s/ok" ]; then ok "種 $s: 60 個の関数"; else ng "種 $s"; fi
done

echo "8y. 連結リストをたどるループ（test-a64/chase_gen.py）: GCC と、並べ替えをしないときと同じ結果"
chasegen() {
    d="$TMP/chase$1"; mkdir -p "$d"
    python3 test-a64/chase_gen.py "$1" > "$d/v.c"
    gcc -O1 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    chasegen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/chase$s/ok" ]; then ok "種 $s: 80 個の関数"; else ng "種 $s"; fi
done

echo "8z. a[X] と a[X + h] の読み書きの混ざったループ（test-a64/step_gen.py）: GCC と、並べ替えをしないときと同じ結果"
stepgen() {
    d="$TMP/step$1"; mkdir -p "$d"
    python3 test-a64/step_gen.py "$1" > "$d/v.c"
    gcc -O1 -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    stepgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/step$s/ok" ]; then ok "種 $s: 80 個の関数"; else ng "種 $s"; fi
done

echo "8A. 小さな memcpy・memset・memcmp と型の読み替え（test-a64/memop_gen.py）: GCC と、並べ替えをしないときと同じ結果"
memopgen() {
    d="$TMP/memop$1"; mkdir -p "$d"
    python3 test-a64/memop_gen.py "$1" 300 > "$d/v.c"
    gcc -O0 -ffp-contract=off -fno-strict-aliasing -w -o "$d/g" "$d/v.c" && "$d/g" > "$d/g.out" || return
    $CC -w -ffp-contract=off -o "$d/s" "$d/v.c" && "$d/s" > "$d/s.out" && cmp -s "$d/g.out" "$d/s.out" || return
    $CC -w -ffp-contract=off -fno-schedule-insns2 -o "$d/n" "$d/v.c" && "$d/n" > "$d/n.out" && cmp -s "$d/g.out" "$d/n.out" && echo ok > "$d/ok"
}
for s in 1 2 3 4; do
    memopgen $s &
done
wait
for s in 1 2 3 4; do
    if [ -f "$TMP/memop$s/ok" ]; then ok "種 $s: 300 個の関数"; else ng "種 $s"; fi
done

echo "8B. 大域変数の読み書き・abs・ubfx・subs・int の受け渡し（test-a64/gvar_gen.py）: GCC と同じ結果（GCC の .o と混ぜても）"
gvargen() {
    d="$TMP/gvar$1"; mkdir -p "$d"
    for p in a b; do
        python3 test-a64/gvar_gen.py "$1" $p > "$d/$p.c"
        gcc -w -O1 -fwrapv -fno-strict-aliasing -c -o "$d/g$p.o" "$d/$p.c" && $CC -w -fno-pie -c -o "$d/s$p.o" "$d/$p.c" &&
            $CC -w -fPIC -S -o "$d/$p.s" "$d/$p.c" && $CC -w -c -o "$d/t$p.o" "$d/$p.s" || return
    done
    gcc -no-pie -o "$d/g" "$d/ga.o" "$d/gb.o" && timeout 10 "$d/g" > "$d/g.out" || return
    for m in "sa sb" "sa gb" "ga sb" "ta tb"; do
        set -- $m
        gcc -no-pie -o "$d/x" "$d/$1.o" "$d/$2.o" && timeout 10 "$d/x" > "$d/x.out" && cmp -s "$d/g.out" "$d/x.out" || return
    done
    echo ok > "$d/ok"
}
for s in 1 2 3 4 5 6 7 8; do
    gvargen $s &
    [ $((s % 4)) -eq 0 ] && wait
done
for s in 1 2 3 4 5 6 7 8; do
    if [ -f "$TMP/gvar$s/ok" ]; then ok "種 $s: $(wc -l < "$TMP/gvar$s/g.out") 行 × 4 通り"; else ng "種 $s"; fi
done

echo "8C. 1 バイトずつの読み書きをまとめる（test-a64/bytes_gen.py）、整数の並べ替え（intblock_gen.py）: GCC と同じ結果"
mixgen() {  # NAME SEED OPTIONS（GCC と両方に）
    d="$TMP/$1$2"; mkdir -p "$d"
    python3 test-a64/$1.py "$2" > "$d/t.c"
    gcc -w -O1 $3 -o "$d/g" "$d/t.c" && $CC -w $3 -o "$d/s" "$d/t.c" && timeout 10 "$d/g" > "$d/g.out" && timeout 10 "$d/s" > "$d/s.out" &&
        cmp -s "$d/g.out" "$d/s.out" && echo ok > "$d/ok"
}
for g in bytes_gen intblock_gen; do
    for s in 1 2 3 4 5 6 7 8 9 10 11 12; do
        mixgen $g $s "$([ $g = bytes_gen ] && echo -fno-strict-aliasing)" &
        [ $((s % 4)) -eq 0 ] && wait
    done
    n=$(ls "$TMP"/$g*/ok 2>/dev/null | wc -l)
    if [ "$n" = 12 ]; then ok "$g: 12 種"; else ng "$g: $n / 12 種"; fi
done
n=$($CC -std=gnu17 -S -o - test-a64/bytes_merge.c | awk '/^"/ { f = $1 } /^\t[a-z]/ && !/^\tret/ { a[f]++ }
    END { for (i = 1; i <= 8; i++) printf "%d ", a["\"f" i "\":"] }')
if [ "$n" = "2 3 2 1 2 1 2 2 " ]; then ok "まとまる（命令の数 $n）"; else ng "まとまらない: $n"; fi

echo "8D. int の添字・上位を捨てる計算・*p++ の並べ方（test-a64/index_gen.py）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen index_gen $s "-fwrapv -ffp-contract=off" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/index_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "index_gen: 8 種"; else ng "index_gen: $n / 8 種"; fi

echo "8E. 状態を持つ switch のループ（test-a64/fsm_gen.py。次の状態へ直接飛ぶ）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen fsm_gen $s "-fwrapv -ffp-contract=off" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/fsm_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "fsm_gen: 8 種"; else ng "fsm_gen: $n / 8 種"; fi
# 飛ぶようになっているか（表引きの分岐が残らない）
n=$($CC -S -o - test-a64/fsm.c | grep -c '	br x')
if [ "$n" = 0 ]; then ok "fsm.c: 表引きが残らない"; else ng "fsm.c: 表引きが $n 個残る"; fi

echo "8F. 変わらない番地への *p += x・比べの値の簡約（test-a64/promote_gen.py）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen promote_gen $s "-ffp-contract=off" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/promote_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "promote_gen: 8 種"; else ng "promote_gen: $n / 8 種"; fi
n=$($CC -S -o - test-a64/promote.c | awk '/^"/ { f = $1; l = 0 } /p2align 3/ { l = 1 } /\tb\.l/ { l = 0 }
    l && /\t(csel|uxtb|mul|madd|str) / { a[f]++ } END { printf "%d %d", a["\"crc\":"], a["\"mul\":"] }')
if [ "$n" = "0 1" ]; then ok "promote.c: ループの中（$n）"; else ng "promote.c: ループの中に余分な命令（$n）"; fi

echo "8G. 値を入れ替えるループ・割り算の余りでの分岐（test-a64/shuffle_gen.py）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen shuffle_gen $s "-fwrapv -ffp-contract=off" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/shuffle_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "shuffle_gen: 8 種"; else ng "shuffle_gen: $n / 8 種"; fi

echo "8H. 条件の中の ?:・カンマ・代入、goto *p、途中の return（test-a64/cond_gen.py）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen cond_gen $s "-fwrapv -ffp-contract=off" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/cond_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "cond_gen: 8 種"; else ng "cond_gen: $n / 8 種"; fi

echo "8I. 値の多い、命令を順に解釈するループ（test-a64/interp_gen.py）: GCC と同じ結果"
for s in 1 2 3 4 5 6 7 8; do
    mixgen interp_gen $s "-fwrapv -fno-strict-aliasing" &
    [ $((s % 4)) -eq 0 ] && wait
done
n=$(ls "$TMP"/interp_gen*/ok 2>/dev/null | wc -l)
if [ "$n" = 8 ]; then ok "interp_gen: 8 種"; else ng "interp_gen: $n / 8 種"; fi
n=$($CC -S -o - test-a64/dispatch.c | grep -c '	br x')
if [ "$n" -ge 7 ]; then ok "dispatch.c: case の終わりごとに振り分け（br が $n 個）"; else ng "dispatch.c: br が $n 個だけ"; fi

echo "8p. volatile の書き込みを 1 命令にまとめない（周辺機器のレジスタ）"
for o in "" -fno-schedule-insns2; do
    n=$($CC $o -S -o - test-a64/volatile_pair.c | awk '/^"/ { f = $1 } /\tstr / { a[f]++ } /\tstp .*\[x[0-9]/ { p[f]++ }
        END { for (i = 1; i <= 7; i++) { f = "\"v" i "\":"; printf "%d/%d ", a[f], p[f] } }')
    if [ "$n" = "2/0 3/0 3/0 2/0 4/0 2/0 6/0 " ]; then ok "volatile ${o:-（既定）}"; else ng "volatile $o: $n"; fi
done

echo "8m. always_inline（書く場所 6 通り）"
if $CC -std=gnu23 -S -o "$TMP/ai.s" test-a64/always_inline.c && ! grep -q 'bl "p' "$TMP/ai.s"; then
    ok "always_inline"
else
    ng "always_inline: 呼び出しが残っている"
fi
if [ "$($CC -std=gnu23 -S -o - test-a64/noinline.c | grep -c 'bl "p')" = 6 ]; then
    ok "noinline"
else
    ng "noinline: 展開された"
fi

echo "8c. GCC と同じ結果になること（test-a64/gccmatch/*.c: va_arg、あふれの確かめなど）"
for f in test-a64/gccmatch/*.c; do
    n=$(basename "$f" .c)
    if gcc -w -o "$TMP/gm_gcc" "$f" -lm && "$TMP/gm_gcc" >"$TMP/gm_gcc.out" &&
       $CC -o "$TMP/gm_slim" "$f" -lm && "$TMP/gm_slim" >"$TMP/gm_slim.out" && cmp -s "$TMP/gm_gcc.out" "$TMP/gm_slim.out"; then
        ok "$n: $(wc -l < "$TMP/gm_gcc.out") 行"
    else
        ng "$n"
        diff "$TMP/gm_gcc.out" "$TMP/gm_slim.out" | head -5 | sed 's/^/       /'
    fi
done

echo "8g. _Complex（test-a64/complex/）: 実行時の関数が libgcc と同じ、GCC との呼び合い、<complex.h>"
X=test-a64/complex
if gcc -O2 -ffp-contract=off -c -o "$TMP/cx_rt_g.o" '-DCX_NAME(x)=my___##x' rt/complex.c &&
   $CC -std=gnu17 -c -o "$TMP/cx_rt_s.o" '-DCX_NAME(x)=my___##x' rt/complex.c &&
   gcc -O2 -ffp-contract=off -o "$TMP/cx_rt_g" $X/rt_test.c "$TMP/cx_rt_g.o" -lm &&
   gcc -O2 -ffp-contract=off -o "$TMP/cx_rt_s" $X/rt_test.c "$TMP/cx_rt_s.o" -lm &&
   "$TMP/cx_rt_g" 300000 >/dev/null && "$TMP/cx_rt_s" 300000 >/dev/null; then
    ok "cc/rt/complex.c の掛け算・割り算が libgcc と一致（GCC・slimcc でコンパイル、30 万回 × 6 関数）"
else
    ng "cc/rt/complex.c が libgcc と違う"
fi
if gcc -c -o "$TMP/cx_lib_g.o" $X/abi_lib.c && $CC -c -o "$TMP/cx_lib_s.o" $X/abi_lib.c &&
   gcc -c -o "$TMP/cx_main_g.o" $X/abi_main.c && $CC -c -o "$TMP/cx_main_s.o" $X/abi_main.c; then
    cx_ok=1
    for m in g s; do for l in g s; do
        gcc -o "$TMP/cx_abi" "$TMP/cx_main_$m.o" "$TMP/cx_lib_$l.o" && "$TMP/cx_abi" >"$TMP/cx_abi_$m$l.out" || cx_ok=0
    done; done
    for c in gs sg ss; do cmp -s "$TMP/cx_abi_gg.out" "$TMP/cx_abi_$c.out" || cx_ok=0; done
    if [ $cx_ok = 1 ]; then ok "引数・戻り値・可変長引数・構造体の中を GCC と呼び合う"; else ng "GCC との呼び合い"; fi
else
    ng "test-a64/complex/abi_*.c をコンパイルできない"
fi
if gcc -o "$TMP/cx_math_g" $X/math.c -lm && "$TMP/cx_math_g" >"$TMP/cx_math_g.out" &&
   $CC -o "$TMP/cx_math_s" $X/math.c -lm && "$TMP/cx_math_s" >"$TMP/cx_math_s.out" &&
   cmp -s "$TMP/cx_math_g.out" "$TMP/cx_math_s.out"; then
    ok "<complex.h> の関数（glibc）: $(wc -l < "$TMP/cx_math_g.out") 行が GCC と同じ"
else
    ng "<complex.h> の関数"
fi

echo "8h. _BitInt の補助の関数を、要るときだけ読む（書き方ごと）"
if sh test-a64/bitint_use.sh "$CC" > "$TMP/bitint_use" 2>&1; then ok "14 通り"; else ng "_BitInt の書き方"; head -8 "$TMP/bitint_use" | sed 's/^/      /'; fi

echo "8i. -g の行番号（addr2line で元のファイルの行に戻る）"
printf '#include <stdio.h>\nstatic int twice(int x) { return x * 2; }\n\nint main(void)\n{\n    return twice(0);\n}\n' > "$TMP/dbg.c"
if "$CC" -g -o "$TMP/dbg" "$TMP/dbg.c" 2> "$TMP/dbg.err" && a=$(nm "$TMP/dbg" | awk '$3 == "main" { print $1 }') &&
   addr2line -e "$TMP/dbg" "$a" 2>&1 | grep -q "/dbg.c:[456]$"; then ok "main の行"; else ng "-g の行番号"; head -5 "$TMP/dbg.err"; fi

echo "9. 自分自身のコンパイル（2 世代目と 3 世代目の一致）"
srcs=$(make -s -f Makefile print-srcs | sed "s/\.c\b//g")
mkdir -p "$TMP/s2" "$TMP/s3"
for f in $srcs; do $CC -c -o "$TMP/s2/$f.o" "$f.c" || ng "2 世代目: $f.c"; done
(cd "$TMP/s2" && "$OLDPWD/$CC" -o slimcc *.o) || ng "2 世代目のリンク"
ln -sf "$PWD/slimcc_headers" "$TMP/s2/slimcc_headers"
for f in $srcs; do "$TMP/s2/slimcc" -c -o "$TMP/s3/$f.o" "$f.c" || ng "3 世代目: $f.c"; done
(cd "$TMP/s3" && "$TMP/s2/slimcc" -o slimcc *.o) || ng "3 世代目のリンク"
if cmp -s "$TMP/s2/slimcc" "$TMP/s3/slimcc"; then ok "2 世代目と 3 世代目が一致"; else ng "2 世代目と 3 世代目が異なる"; fi

echo "10. 内蔵アセンブラと GNU as の比較（セクション、リロケーション、シンボル）"
mkdir -p "$TMP/asm"
for f in test/*.c; do
    $CC -S -Itest/ --tmpflagstdgnu2y -o "$TMP/asm/t_$(basename "$f" .c).s" "$f" 2>/dev/null
done
for f in $srcs; do
    $CC -S -o "$TMP/asm/cc_$f.s" "$f.c"
done
for seed in 1 2 3; do
    python3 test-a64/asm_gen.py "$TMP/asm/gen$seed.s" $seed
done
# 手書きのテスト（.macro、リテラルプール、SYS 命令）と、Monocs の .S（前処理したもの）
for f in test-a64/asm/*.asm; do
    cp "$f" "$TMP/asm/hand_$(basename "$f" .asm).s"
done
for f in ../os/arch/aarch64/boot.S ../os/arch/aarch64/vectors.S; do
    gcc -E -P -x assembler-with-cpp -o "$TMP/asm/os_$(basename "$f" .S).s" "$f"
done
if sh test-a64/asm_compare.sh "$TMP/asm" "$TMP"/asm/*.s >"$TMP/out" 2>&1; then
    ok "$(tail -1 "$TMP/out")"
else
    ng "内蔵アセンブラ"
    tail -20 "$TMP/out" | sed 's/^/       /'
fi

echo "11. ELF の .o（内蔵アセンブラと GNU as の .o を test-a64/objdump.py で比べる）"
mkdir -p "$TMP/elf"
same=0
for f in test/*.c $(for s in $srcs; do echo "$s.c"; done); do
    b=$(echo "$f" | tr / _)
    if ! $CC -c -Itest/ --tmpflagstdgnu2y -o "$TMP/elf/$b.ia.o" "$f" 2>"$TMP/out" ||
       ! $CC -fno-integrated-as -c -Itest/ --tmpflagstdgnu2y -o "$TMP/elf/$b.gas.o" "$f" 2>>"$TMP/out"; then
        ng "$f のコンパイル"
        continue
    fi
    python3 test-a64/objdump.py "$TMP/elf/$b.ia.o" > "$TMP/elf/ia.txt"
    python3 test-a64/objdump.py "$TMP/elf/$b.gas.o" > "$TMP/elf/gas.txt"
    if cmp -s "$TMP/elf/ia.txt" "$TMP/elf/gas.txt"; then
        same=$((same + 1))
    else
        ng "$f の .o が一致しない"
    fi
    if readelf -a "$TMP/elf/$b.ia.o" 2>&1 >/dev/null | grep -qi 'warn\|error'; then
        ng "$f の .o に readelf が警告を出した"
    fi
done
ok "$same 本の .o が一致"

echo "12. libslimcc（slimcc-jit で test/*.c をメモリ上でコンパイル・リンク・実行）"
make -s slimcc-jit CFLAGS=-O2 >/dev/null 2>&1 || ng "slimcc-jit のビルド"
unsupported=$(awk '/^test\// { print $1 }' test-a64/jit_unsupported.txt)
pass=0
for f in test/*.c; do
    echo "$unsupported" | grep -qx "$f" && continue
    # test/macro.c は __TIME__ を使うので、2 回のコンパイルが秒の変わり目をまたぐと一致しない（1 回だけにする）
    rep=2
    [ "$f" = test/macro.c ] && rep=1
    if timeout 120 ./slimcc-jit -Itest --tmpflagstdgnu2y -repeat $rep "$f" >"$TMP/out" 2>&1; then
        pass=$((pass + 1))
    else
        ng "$f"
        tail -2 "$TMP/out" | sed 's/^/       /'
    fi
done
ok "$pass 本が通過（対象外の $(echo "$unsupported" | grep -c .) 本を除く）"
r=$(./slimcc-jit -Itest --tmpflagstdgnu2y -repeat 100 test/function.c 2>&1 >/dev/null | grep 'compile #' | sed 's/.*max RSS \([0-9]*\) KB/\1/' | tr '\n' ' ')
set -- $r
if [ $# -eq 2 ] && [ $(( $2 - $1 )) -lt 4096 ]; then
    ok "100 回コンパイルしても、メモリ使用量がほぼ増えない（$1 KB → $2 KB）"
else
    ng "100 回のコンパイルでメモリ使用量が増えた（$r）"
fi

pass=0
for f in test/*.c; do
    echo "$unsupported" | grep -qx "$f" && continue
    if timeout 120 ./slimcc-jit -Itest --tmpflagstdgnu2y -roundtrip "$f" >"$TMP/out" 2>&1; then
        pass=$((pass + 1))
    else
        ng "$f（書いて読み戻したもの）"
        tail -2 "$TMP/out" | sed 's/^/       /'
    fi
done
ok "コンパイルした結果を書いて読み戻したもの（slimcc_obj_save・load。Monocs のキャッシュ）でも $pass 本が通過"
gcc -o "$TMP/link_gcc" test-a64/link/a.c test-a64/link/b.c && "$TMP/link_gcc" x > "$TMP/link_gcc.out"
if ./slimcc-jit test-a64/link/a.c test-a64/link/b.c -- x > "$TMP/link_jit.out" 2>&1 &&
   cmp -s "$TMP/link_gcc.out" "$TMP/link_jit.out"; then
    ok "複数のオブジェクトのリンク（static・弱い定義・ほかのファイルの関数と変数）が GCC と同じ"
else
    ng "複数のオブジェクトのリンク"
    diff "$TMP/link_gcc.out" "$TMP/link_jit.out" | head -5 | sed 's/^/       /'
fi
if ./slimcc-jit test-a64/link/a.c test-a64/link/b.c test-a64/link/dup.c 2>&1 | grep -q "multiple definition of 'counter'"; then
    ok "強い定義が 2 つあればリンクのエラー"
else
    ng "強い定義が 2 つあってもエラーにならない"
fi

echo "13. 実行時ライブラリ（rt/softfp128.c を libgcc と比べる。結果と例外フラグ、4 つの丸めモード）"
if gcc -O2 -DRT_TEST -DTEST_ALL -o "$TMP/test_softfp" rt/test_softfp.c rt/softfp128.c rt/softfp128_conv.c &&
   r=$("$TMP/test_softfp" 1000000 | tail -1) && echo "$r" | grep -q ' 0 failures'; then
    ok "GCC でコンパイルした版: $r"
else
    ng "GCC でコンパイルした版: $r"
fi
if ./slimcc -DRT_TEST -c -o "$TMP/softfp_slim.o" rt/softfp128.c &&
   ./slimcc -DRT_TEST -c -o "$TMP/softfp_conv_slim.o" rt/softfp128_conv.c &&
   gcc -O2 -DRT_TEST -DTEST_ALL -o "$TMP/test_softfp_slim" rt/test_softfp.c "$TMP/softfp_slim.o" "$TMP/softfp_conv_slim.o" &&
   r=$("$TMP/test_softfp_slim" 300000 | tail -1) && echo "$r" | grep -q ' 0 failures'; then
    ok "slimcc でコンパイルした版: $r"
else
    ng "slimcc でコンパイルした版: $r"
fi

echo "14. long double と 10 進の変換（os/libc/ldtoa.c・strtold.c を glibc と比べる）"
LDTOA="../os/libc/ldtoa.c ../os/libc/strtold.c ../os/libc/decimal.c"
if gcc -O2 -DLDTOA_TEST -o "$TMP/test_ldtoa" ../tools/picolibc/test_ldtoa.c $LDTOA &&
   r=$("$TMP/test_ldtoa" 3000 | tail -1) && echo "$r" | grep -q ' 0 failures'; then
    ok "GCC でコンパイルした版: $r"
else
    ng "GCC でコンパイルした版: $r"
fi
slim_ldtoa() {
  for f in $LDTOA; do ./slimcc -DLDTOA_TEST -c -o "$TMP/slim_$(basename "$f" .c).o" "$f" || return 1; done
}
if slim_ldtoa &&
   gcc -O2 -o "$TMP/test_ldtoa_slim" ../tools/picolibc/test_ldtoa.c "$TMP/slim_ldtoa.o" "$TMP/slim_strtold.o" "$TMP/slim_decimal.o" &&
   r=$("$TMP/test_ldtoa_slim" 1000 | tail -1) && echo "$r" | grep -q ' 0 failures'; then
    ok "slimcc でコンパイルした版: $r"
else
    ng "slimcc でコンパイルした版: $r"
fi

echo "15. エラーの表示（test-a64/diag/*.c の標準エラーが *.expect と同じか。GCC と同じ形、よくあるまちがいの文）"
n=0; bad=0
for f in test-a64/diag/*.c; do
    n=$((n + 1))
    out=$(cd test-a64/diag && ../../slimcc -fsyntax-only "$(basename "$f")" 2>&1 >/dev/null)
    if [ "$out" != "$(cat "${f%.c}.expect")" ]; then
        bad=$((bad + 1))
        echo "    違う: $f"
        echo "$out" | diff "${f%.c}.expect" - | head -8 | sed 's/^/      /'
    fi
done
(cd test-a64/optinfo && ../../slimcc -fopt-info-all -c -o "$TMP/oi1.o" loops.c 2>&1 | diff loops.expect - > "$TMP/oi") || { bad=$((bad + 1)); head -8 "$TMP/oi"; }
./slimcc -c -o "$TMP/oi2.o" test-a64/optinfo/loops.c && cmp -s "$TMP/oi1.o" "$TMP/oi2.o" || { bad=$((bad + 1)); echo "    -fopt-info で .o が変わる"; }
[ $bad -eq 0 ] && ok "$n ファイルと -fopt-info" || ng "$bad / $n ファイルが違う"

echo "16. メモリリーク（libslimcc で何度もコンパイルして、使っているヒープが増えないか。誤りのあるソースも）"
make -s -f Makefile CFLAGS="-O2" slimcc-leak > /dev/null 2>&1 || ng "slimcc-leak を作れない"
if ls test-a64/leak/* test-a64/diag/*.c test-a64/gccmatch/*.c test/*.c | xargs -P4 -n6 ./slimcc-leak > "$TMP/leak"; then
    ok "$(awk '{ n += $2 } END { print n }' "$TMP/leak") ファイル"
else
    ng "もれがある"
    head -8 "$TMP/leak" | sed 's/^/      /'
fi

echo "17. 途中で落ちた後のコンパイル（いろいろな所で longjmp で抜けてから、別のファイルが同じ結果か）"
make -s -f Makefile CFLAGS="-O2" slimcc-abort > /dev/null 2>&1 || ng "slimcc-abort を作れない"
O=../tools/test/openmp
if for f in $O/omptest.c $O/vla.c $O/target.c test/builtin.c test/function.c test/vla.c test/asm.c test/switch.c; do
       echo "$f $O/omptest.c"; echo "-g $f $O/omptest.c"
   done | xargs -P4 -L1 ./slimcc-abort -n 40 > "$TMP/abort" 2>/dev/null; then
    ok "$(awk '/ bad$/ { n += $3 } END { print n }' "$TMP/abort") 回"
else
    ng "落ちた後のコンパイルがおかしい"
    grep -v "^0 of" "$TMP/abort" | head -8 | sed 's/^/      /'
fi
# 途中から先のメモリの確保がすべて失敗しても、落ちずに誤りになり、欠けた結果を返さず、次のコンパイルが正しいか
if for f in $O/omptest.c "-g $O/target.c" test/function.c "-g test/builtin.c" test/vla.c test/asm.c; do
       echo "$f $O/omptest.c"
   done | xargs -P4 -L1 ./slimcc-abort -oom -n 40 > "$TMP/oom" 2>/dev/null; then
    ok "メモリ不足 $(awk '/ bad$/ { n += $3 } END { print n }' "$TMP/oom") 回"
else
    ng "メモリ不足の後がおかしい"
    grep -v "^0 of" "$TMP/oom" | head -8 | sed 's/^/      /'
fi

echo "18. 作る側が、展開する関数の構文木に書き込まない（slimcc-guard: 書けばその場で落ちる。docs/slimcc-compile-speed.md の 12）"
make -s -j4 -f Makefile CFLAGS="-O1" slimcc-guard > /dev/null 2>&1 || ng "slimcc-guard を作れない"
mkdir -p "$TMP/guard"
for s in 1 2 3; do
    python3 test-a64/interp_gen.py $s > "$TMP/guard/i$s.c"
    python3 test-a64/fsm_gen.py $s > "$TMP/guard/f$s.c"
done
n=$(ls *.c test/*.c test-a64/gccmatch/*.c test-a64/bench/*.c ../tools/slimcc/bench/*.c "$TMP"/guard/*.c | xargs -P4 -I@ sh -c '
    ./slimcc-guard -w -Itest -c -o /dev/null "$1" > /dev/null 2>&1 && echo ok && exit
    ./slimcc -w -Itest -c -o /dev/null "$1" > /dev/null 2>&1 && echo "落ちた: $1"' sh @ | sort | uniq -c)
if echo "$n" | grep -q '落ちた' || ! echo "$n" | grep -q ok; then ng "構文木に書いた"; echo "$n" | head -8; else ok "$n"; fi

echo "19. 1 つのファイルを手分けして作る（gen_jobs.c。でたらめな待ちで順番をずらしても、1 本のときと同じ .o か。docs/slimcc-compile-speed.md の 14）"
make -s -j4 -f Makefile CFLAGS="-O2" slimcc-jit-par > /dev/null 2>&1 || ng "slimcc-jit-par を作れない"
n=$(ls *.c test/*.c test-a64/gccmatch/*.c test-a64/bench/*.c ../tools/slimcc/bench/*.c "$TMP"/guard/*.c | xargs -P4 -I@ sh -c '
    o="$2/par.$$"
    SLIMCC_THREADS=1 ./slimcc-jit-par -std=gnu2y -Itest -o "$o.1" "$1" > "$o.e1" 2>&1; r1=$?
    SLIMCC_THREADS=4 SLIMCC_JITTER=$$ ./slimcc-jit-par -std=gnu2y -Itest -o "$o.2" "$1" > "$o.e2" 2>&1; r2=$?
    if [ $r1 != $r2 ] || ! cmp -s "$o.e1" "$o.e2"; then echo "違う（$r1・$r2）: $1"
    elif [ $r1 != 0 ]; then echo "エラーも同じ"
    elif cmp -s "$o.1" "$o.2"; then echo ok
    else echo "違う: $1"; fi
    rm -f "$o".*' sh @ "$TMP" | sort | uniq -c)
if echo "$n" | grep -q '違う' || ! echo "$n" | grep -q ok; then ng "手分けすると変わる"; echo "$n" | head -8; else ok "$n"; fi
# 1 回だけメモリの確保に失敗: 残りを作り直して、正しい結果か、誤りになる
if for f in $O/omptest.c test/function.c test/vla.c test/asm.c; do
       echo "-oom -n 30 $f $O/omptest.c"; echo "-oom1 -n 30 $f $O/omptest.c"
   done | SLIMCC_THREADS=4 xargs -P4 -L1 ./slimcc-abort > "$TMP/oom" 2>/dev/null; then
    ok "手分けの間のメモリ不足 $(awk '/ bad$/ { n += $3 } /^recovered/ { r += $2 } END { print n " 回（うち " r " 回は正しい結果まで）" }' "$TMP/oom")"
else
    ng "手分けの間のメモリ不足の後がおかしい"
    grep -v "^0 of" "$TMP/oom" | head -8 | sed 's/^/      /'
fi
if ls test-a64/gccmatch/*.c test/*.c | SLIMCC_THREADS=4 xargs -P4 -n6 ./slimcc-leak > "$TMP/leak"; then ok "もれなし"; else ng "もれがある"; head -8 "$TMP/leak"; fi
if n=$(python3 test-a64/par_vars.py); then ok "作る側が見るコアごとの変数 $n"; else ng "$n"; fi

[ $status -eq 0 ] && echo "すべて成功" || echo "失敗あり"
exit $status
