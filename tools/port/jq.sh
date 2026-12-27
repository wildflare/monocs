#!/bin/sh
# jq（JSON の道具。MIT）を Monocs でソースのまま動かすためのフォルダを作る（2026-12-27）。正規表現の Oniguruma（BSD）と
# decNumber（ICU のライセンス）は、jq の配布物に入っているものを使う。
#   1. jq-VERSION.tar.gz を取ってきて、GitHub の Release が載せている SHA-256 で確かめる
#   2. Pi 5 で configure を cross として流し（tools/port/monocs-cc）、make でつながることを確かめる（足りない関数がないか）
#   3. OUTDIR に、使う .c・.h と、make が作った builtin.inc・config.h など、compile_flags.txt、COPYING を集める
# 使い方: sh tools/port/jq.sh [OUTDIR]（既定 build/port/jq-monocs）。前に make sdimage（build/monocs-root）
#   実機へ: python3 tools/uart/nos.py pushdir OUTDIR /root/apps/jq
set -e
cd "$(dirname "$0")/../.."
R=$(pwd)
V=1.8.2
H=71b8d6e8f5fe81f6c6d0d110e3892251f6ce76ed095abd315e26e6e1193af3af
OUT=${1:-build/port/jq-monocs}
W=build/port
F=$W/dl/jq-$V.tar.gz
mkdir -p "$W/dl" "$W/src/jq-dl"
[ -f "$F" ] || curl -sfL -o "$F" "https://github.com/jqlang/jq/releases/download/jq-$V/jq-$V.tar.gz"
echo "$H  $F" | sha256sum -c --quiet - || { echo "$0: $F does not match its hash" >&2; exit 1; }
[ -d "$W/src/jq-dl/jq-$V" ] || tar xzf "$F" -C "$W/src/jq-dl"
S=$R/$W/src/jq-dl/jq-$V
B=$W/jq-build
rm -rf "$B"
mkdir -p "$B"
(cd "$B" && "$S/configure" --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu CC="$R/tools/port/monocs-cc" \
    CFLAGS="-std=gnu17" --with-oniguruma=builtin --disable-docs --disable-maintainer-mode --disable-shared \
    --enable-static --disable-dependency-tracking --prefix=/usr > configure.log 2>&1) ||
    { echo "$0: configure failed ($B/configure.log)" >&2; exit 1; }
make -j4 -C "$B" > "$B/make.log" 2>&1 ||
    { echo "$0: make failed ($B/make.log)" >&2; grep -E "error:|undefined ref" "$B/make.log" | head >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/src" "$OUT/vendor/decNumber" "$OUT/vendor/oniguruma/src"
cp "$S"/src/*.h "$OUT/src/"
cp "$B"/src/builtin.inc "$B"/src/version.h "$OUT/src/"
echo '#define JQ_CONFIG "--with-oniguruma=builtin"' > "$OUT/src/config_opts.inc"
cp "$S"/vendor/decNumber/*.h "$OUT/vendor/decNumber/"
cp "$S"/vendor/oniguruma/src/*.h "$B/vendor/oniguruma/src/config.h" "$OUT/vendor/oniguruma/src/"
# make がコンパイルした .o のもとの .c（ほかの .c に読み込まれるだけのものは、下の grep で足す）
(cd "$B" && find src vendor -name '*.o') | sed 's/\.o$/.c/' | while read -r f; do
    cp "$S/$f" "$OUT/$f"
done
(cd "$OUT" && grep -rhoE '^#include "[a-z0-9_]+\.c"' vendor/oniguruma/src | sort -u | sed 's/.*"\(.*\)"/\1/') | while read -r f; do
    [ -f "$OUT/vendor/oniguruma/src/$f" ] && continue
    cp "$S/vendor/oniguruma/src/$f" "$OUT/vendor/oniguruma/src/"
    echo "vendor/oniguruma/src/$f" >> "$OUT/.runignore"
done
cp "$S/COPYING" "$OUT/"
cp "$S/vendor/oniguruma/COPYING" "$OUT/vendor/oniguruma/"
cp "$S/vendor/decNumber/ICU-license.html" "$OUT/vendor/decNumber/" 2>/dev/null || true
# configure が決めた -D（Makefile の DEFS と AM_CPPFLAGS。シェルの引用を解いて 1 行に 1 つ）
{
    echo '-std=gnu17'
    make -s -C "$B" -f - print-defs <<'M'
include Makefile
print-defs:
	@for d in $(DEFS) $(AM_CPPFLAGS) $(CPPFLAGS); do echo "$$d"; done
M
    printf '%s\n' -DHAVE_CONFIG_H -I. -Isrc -Ivendor -Ivendor/decNumber -Ivendor/oniguruma/src
} | grep -vE "^-I(\.\.|\./|/)" > "$OUT/compile_flags.txt"
if grep -q "$HOME" -r "$OUT"; then echo "$0: a home path is left in $OUT" >&2; exit 1; fi
echo "$OUT: $(find "$OUT" -name '*.c' | wc -l) .c files, $(du -sh "$OUT" | cut -f1)"
