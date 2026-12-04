#!/bin/sh
# GNU nano を Monocs でソースのまま動かすためのフォルダを作る（2026-12-04。nano は GPLv3 なのでリポジトリには
# 入れない。vim・Lua と同じく、実機の /root/apps/nano に置く）。
#   1. nano-VERSION.tar.xz を取ってきて、署名（gnu-keyring.gpg）を確かめる
#   2. Pi 5 で configure を cross として流す（tools/port/monocs-cc。ncurses は build/lib/ncursesw = -lncursesw）
#      fork・exec を使う機能（スペルチェック・lint・整形）と libmagic は外す
#   3. make でつながることを確かめる（足りない関数がないか。中身は作らない）
#   4. OUTDIR に、src（nano の .c・.h）、lib（gnulib: libgnu.a に入る .c と、ヘッダー（configure が作った
#      stdio.h などの置き換えを含む））、config.h、compile_flags.txt（-lncursesw）、.runignore（ほかの .c が
#      #include するだけの .c）、COPYING を集める
# 使い方: sh tools/port/nano.sh [OUTDIR]（既定 build/port/nano-monocs）。前に make sdimage（build/lib と monocs-root）
#   実機へ: python3 tools/uart/nos.py pushdir OUTDIR /root/apps/nano、nanorc の例は doc/sample.nanorc
set -e
cd "$(dirname "$0")/../.."
R=$(pwd)
V=9.3
OUT=${1:-build/port/nano-monocs}
W=build/port
mkdir -p "$W/dl" "$W/src"
if [ ! -f "$W/dl/nano-$V.tar.xz" ]; then
    (cd "$W/dl" && curl -sfO "https://ftp.gnu.org/gnu/nano/nano-$V.tar.xz" &&
        curl -sfO "https://ftp.gnu.org/gnu/nano/nano-$V.tar.xz.sig" &&
        curl -sfO https://ftp.gnu.org/gnu/gnu-keyring.gpg)
fi
gpg --keyring "$W/dl/gnu-keyring.gpg" --no-default-keyring --verify "$W/dl/nano-$V.tar.xz.sig" "$W/dl/nano-$V.tar.xz" 2>/dev/null ||
    { echo "$0: the signature of nano-$V.tar.xz does not match" >&2; exit 1; }
[ -d "$W/src/nano-$V" ] || tar xJf "$W/dl/nano-$V.tar.xz" -C "$W/src"
S=$R/$W/src/nano-$V
B=$W/nano-build
rm -rf "$B"
mkdir -p "$B"
(cd "$B" && "$S/configure" --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu \
    CC="$R/tools/port/monocs-cc" CFLAGS="-std=gnu17" CPPFLAGS="-D_GNU_SOURCE -I$R/build/lib/ncursesw" \
    --prefix=/root/.local --sysconfdir=/etc --disable-nls --disable-speller --disable-linter --disable-formatter \
    --disable-libmagic --enable-utf8 --disable-threads --disable-dependency-tracking --enable-cross-guesses=risky \
    > configure.log 2>&1) || { echo "$0: configure failed ($B/configure.log)" >&2; exit 1; }
make -C "$B" > "$B/make.log" 2>&1 || { echo "$0: make failed ($B/make.log)" >&2; grep -E "error|undefined" "$B/make.log" | head >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/src" "$OUT/lib"
cp "$S"/src/*.c "$S"/src/*.h "$B/src/revision.h" "$OUT/src/"
(cd "$S/lib" && find . -name '*.h' -o -name '*.c') | while read -r f; do
    mkdir -p "$OUT/lib/$(dirname "$f")"
    cp "$S/lib/$f" "$OUT/lib/$f"
done
(cd "$B/lib" && find . -name '*.h') | while read -r f; do
    mkdir -p "$OUT/lib/$(dirname "$f")"
    cp "$B/lib/$f" "$OUT/lib/$f"
done
cp "$B/config.h" "$S/COPYING" "$OUT/"
[ -f "$B/doc/sample.nanorc" ] && cp "$B/doc/sample.nanorc" "$OUT/"
# gnulib: libgnu.a のメンバー（フォルダ/libgnu_a-名前.o）の .c をコンパイルする。ほかの .c は読み込まれるだけか、
# この設定では使わないもの（.runignore）
: > "$OUT/.runignore"
(cd "$OUT/lib" && find . -name '*.c' | sed 's|^\./||' | sort) | while read -r f; do
    d=$(dirname "$f")
    [ -f "$B/lib/$d/libgnu_a-$(basename "$f" .c).o" ] || echo "lib/$f" >> "$OUT/.runignore"
done
cat > "$OUT/compile_flags.txt" <<'F'
-std=gnu17
-DHAVE_CONFIG_H
-D_DEFAULT_SOURCE
-D_XOPEN_SOURCE=600
-D_GNU_SOURCE
-DLOCALEDIR="/root/.local/share/locale"
-DSYSCONFDIR="/etc"
-I.
-Ilib
-Isrc
-lncursesw
F
echo "$OUT: $(find "$OUT" -name '*.c' | wc -l) .c files ($(wc -l < "$OUT/.runignore") only included)"
