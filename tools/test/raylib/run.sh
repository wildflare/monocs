#!/bin/sh
# -lraylib の試験。
#   sh tools/test/raylib/run.sh [quick]    Linux: 無改造の raylib と同じ絵か、端末に出た絵・キー・マウス・終わり方（GCC の検査付き）
#   sh tools/test/raylib/run.sh monocs|hw  QEMU の Monocs（KERNEL=… で選ぶ。先に make sdimage）・実機でも同じ絵か
cd "$(dirname "$0")/../../.." || exit 1
T=$PWD/tools/test/raylib D=$PWD/build/raylib-test
R=$PWD/third_party/raylib/src
mkdir -p "$D/real" "$D/mine"
sh tools/raylib/mkraylib.sh "$D/lib" || exit 1
L=$D/lib
FLAGS="$(grep -v '^-[Is]' "$L/compile_flags.txt" | tr '\n' ' ') -I$L -I$L/src"
SAN="-O1 -g -fsanitize=address,undefined -fno-sanitize=shift-base,float-cast-overflow"
if [ ! -f "$D/real/done" ]; then
    for f in rcore rshapes rtextures rtext rmodels; do
        gcc -std=gnu11 -O2 -w -ffp-contract=off -DPLATFORM_MEMORY -DGRAPHICS_API_OPENGL_SOFTWARE -DRLSW_FRAMEBUFFER_OUTPUT_BGRA=false -DSUPPORT_FILEFORMAT_JPG=1 -D_GNU_SOURCE -I"$R" -c "$R/$f.c" -o "$D/real/$f.o" &
    done
    wait
    touch "$D/real/done"
fi
build() {       # build OUT.o オプション… FILE.c: 前処理の結果が前と同じなら作り直さない
    o=$1; shift
    n=$(echo "$*"; gcc -std=gnu11 "$@" -E -P | sha256sum)
    [ -f "$o" ] && [ "$n" = "$(cat "$o.sum" 2> /dev/null)" ] && return
    gcc -std=gnu11 "$@" -c -o "$o" && echo "$n" > "$o.sum"
}
for f in "$L"/src/*.c; do build "$D/mine/$(basename "$f" .c).o" -O2 -w -ffp-contract=off $FLAGS "$f" & done
for f in termscreen termsixel termkeys; do build "$D/$f.san.o" $SAN -Wall -Wextra $FLAGS "$L/src/$f.c" & done
build "$D/rcore.san.o" $SAN -w $FLAGS "$L/src/rcore.c" &
wait
gcc -std=gnu2x -w -DUPSIDE_DOWN -I"$R" "$T/same.c" "$D"/real/*.o -lm -o "$D/same.real" || exit 1
gcc -std=gnu2x -w -I"$L" "$T/same.c" "$D"/mine/*.o -lm -fopenmp -o "$D/same" || exit 1
REST=$(ls "$D"/mine/*.o | grep -v -e rcore -e termscreen -e termsixel -e termkeys)
gcc -std=gnu2x -Wall $SAN -I"$L" "$T/input.c" "$D"/*.san.o $REST -lm -fopenmp -o "$D/input" || exit 1
gcc -std=gnu2x -Wall $SAN -I"$L" "$T/random.c" "$D"/term*.san.o "$D"/mine/rcore.o $REST -lm -fopenmp -o "$D/random" || exit 1
bad=0
(cd "$D" && ./same.real real.txt > /dev/null && RAYLIB_TERMINAL=none ./same mine.txt < /dev/null > /dev/null) || bad=1
if cmp -s "$D/real.txt" "$D/mine.txt"; then echo "ok    same pictures as the unmodified raylib ($(wc -l < "$D/real.txt") scenes)"; else echo "FAIL  pictures"; diff "$D/real.txt" "$D/mine.txt"; bad=1; fi
# 色の番号の絵（term_show_indexed。DOOM が使う）: 出した Sixel を絵に戻して比べる
if gcc -std=gnu11 -Wall $SAN -fopenmp -Wl,--wrap=write -I"$L/src" -I"$L" -o "$D/indexed" "$T/indexed.c" && ASAN_OPTIONS=detect_leaks=0 "$D/indexed" 2> "$D/indexed.log"
then echo "ok    $(cat "$D/indexed.log")"; else echo "FAIL  indexed"; tail -n 3 "$D/indexed.log"; bad=1; fi
case "$1" in
quick) exit $bad ;;
monocs | hw)        # Linux で描いたものと比べる（計算は最後の桁まで同じではないので、絵で比べる: same.py）
    sh "$T/monocs.sh" "$1" "$D" || bad=1
    exit $bad ;;
esac
export ASAN_OPTIONS=detect_leaks=0
for p in picture1 picture2 picture3 picture4 direct input ends; do python3 "$T/test.py" "$D" $p > "$D/$p.log" 2>&1 || echo $p >> "$D/failed" & done
wait
cat "$D"/picture1.log "$D"/picture2.log "$D"/picture3.log "$D"/picture4.log "$D"/direct.log "$D"/input.log "$D"/ends.log
if [ -f "$D/failed" ]; then rm "$D/failed"; bad=1; fi
exit $bad
