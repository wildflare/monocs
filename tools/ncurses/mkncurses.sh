#!/bin/sh
# ncurses（third_party/ncurses。6.6、無改造）から、SD カードの /usr/lib/ncursesw（-lncursesw）を OUTDIR に作る（2026-12-04）。
#   1. Pi 5 で configure を cross として流す（コンパイラは tools/port/monocs-cc = Monocs のヘッダーの slimcc。
#      端末の記述は xterm-256color だけをライブラリに組み込む（--with-fallbacks、--disable-database。Monocs に terminfo の
#      データベースはない））。生成するソース（names.c、fallback.c など）は make で作る。結果は build/ncurses-gen に
#      覚え、third_party/ncurses・os/api/api.def・このスクリプトが同じなら作り直さない
#   2. OUTDIR: 上に公開のヘッダー（curses.h など。ncursesw/ にも）、src/ にライブラリの .c（ncurses/ncurses の
#      Makefile が作るものだけ。フォルダの形はそのまま: <base/sigaction.c> のように読み込むため）と、中だけのヘッダー
# 使い方: sh tools/ncurses/mkncurses.sh OUTDIR（tools/tls/mklib.sh から。picolibc の後）
set -e
OUT=$1
[ -n "$OUT" ] || { echo "usage: $0 OUTDIR" >&2; exit 2; }
cd "$(dirname "$0")/../.."
R=$(pwd)
SRC=third_party/ncurses
G=build/ncurses-gen
[ -f "$SRC/configure" ] || { echo "$0: $SRC がない（git submodule update --init third_party/ncurses）" >&2; exit 1; }
[ -d build/monocs-root/usr/include ] || sh tools/port/sysroot.sh

KEY=$( (git -C "$SRC" rev-parse HEAD 2>/dev/null || echo none; cat os/api/api.def tools/ncurses/mkncurses.sh tools/port/monocs-cc) | sha256sum | cut -c1-16)
if [ "$(cat "$G/stamp" 2>/dev/null)" != "$KEY" ]; then
    rm -rf "$G"
    mkdir -p "$G"
    (cd "$G" && "$R/$SRC/configure" --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu \
        CC="$R/tools/port/monocs-cc" BUILD_CC=gcc CFLAGS="-std=gnu17" CPPFLAGS="-D_GNU_SOURCE" \
        --prefix=/usr --without-cxx --without-cxx-binding --without-ada --without-progs --without-tests \
        --without-manpages --enable-widec --disable-database --with-fallbacks=xterm-256color --without-shared \
        --with-normal --without-debug --without-profile --disable-db-install --without-pkg-config \
        --disable-home-terminfo --without-gpm --disable-stripping --disable-termcap > configure.log 2>&1) ||
        { echo "$0: configure failed ($G/configure.log)" >&2; exit 1; }
    make -C "$G/include" > "$G/make.log" 2>&1 && make -C "$G/ncurses" sources >> "$G/make.log" 2>&1 ||
        { echo "$0: make failed ($G/make.log)" >&2; exit 1; }
    echo "$KEY" > "$G/stamp"
fi

rm -rf "$OUT"
mkdir -p "$OUT/src" "$OUT/ncursesw"
# ライブラリの .c: Makefile の「../objects/名前$o : ソース」から
sed -n 's|^\.\./objects/[A-Za-z0-9_]*\$o[ \t]*:[ \t]*\([^ \t\\]*\.c\).*|\1|p' "$G/ncurses/Makefile" | while read -r f; do
    case "$f" in
    ./*)         cp "$G/ncurses/${f#./}" "$OUT/src/"; continue ;;     # 生成したもの（names.c など）
    '$(base)'/*)   rel=base/${f#*/} ;;
    '$(serial)'/*) rel=tty/${f#*/} ;;
    '$(tinfo)'/*)  rel=tinfo/${f#*/} ;;
    '$(trace)'/*)  rel=trace/${f#*/} ;;
    '$(wide)'/*)   rel=widechar/${f#*/} ;;
    *) echo "$0: unknown source $f" >&2; exit 1 ;;
    esac
    mkdir -p "$OUT/src/$(dirname "$rel")"
    cp "$SRC/ncurses/$rel" "$OUT/src/$rel"
done
# 読み込まれるだけの .c（ほかの .c が #include する。単独ではコンパイルしない: .runignore）
cp "$SRC/ncurses/base/sigaction.c" "$OUT/src/base/"
cp "$SRC/include/capdefaults.c" "$OUT/src/"
printf 'src/base/sigaction.c\nsrc/capdefaults.c\n' > "$OUT/.runignore"
# 中だけのヘッダー
rm -f "$OUT/src/link_test.c"   # リンクの試験用（ライブラリには入らない）
cp "$SRC"/ncurses/*.h "$OUT/src/"
for d in base tinfo tty widechar trace; do
    for h in "$SRC/ncurses/$d"/*.h; do [ -f "$h" ] && mkdir -p "$OUT/src/$d" && cp "$h" "$OUT/src/$d/"; done
done
cp "$SRC"/include/*.h "$OUT/src/"
cp "$G"/include/*.h "$OUT/src/"
cp "$G"/ncurses/*.h "$OUT/src/"
rm -f "$OUT/src/config.h"
# 公開のヘッダー（Linux の /usr/include/ncursesw と同じ名前）
for h in curses.h term.h termcap.h unctrl.h ncurses_dll.h; do
    cp "$G/include/$h" "$OUT/"
    cp "$G/include/$h" "$OUT/ncursesw/"
done
cp "$G/include/curses.h" "$OUT/ncurses.h"
cp "$G/include/curses.h" "$OUT/ncursesw/ncurses.h"
cp "$SRC/COPYING" "$OUT/COPYING"
cat > "$OUT/compile_flags.txt" <<'F'
-std=gnu17
-D_GNU_SOURCE
-DHAVE_CONFIG_H
-DBUILDING_NCURSES
-DNCURSES_STATIC
-DNDEBUG
-Isrc
-I.
F
# 生成したファイルの注釈に、この機械のリポジトリのパスが入る（MKkey_defs.sh など）。SD カードのイメージで配るので消す
grep -rlF "$R/" "$OUT" | while read -r f; do sed -i "s|$R/||g" "$f"; done
if grep -rqF "$R" "$OUT"; then echo "$0: $R is left in $OUT" >&2; exit 1; fi
echo "$OUT: $(find "$OUT/src" -name '*.c' | wc -l) .c files"
