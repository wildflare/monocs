#!/bin/sh
# jq（JSON の道具。third_party/jq。1.8.2、無改造。MIT）から、SD カードの /usr/bin/jq（フォルダのアプリ）を作る（2026-12-27）。
# 正規表現は、jq が決めた版の Oniguruma（third_party/oniguruma。無改造。BSD）。
#   1. build/jq-gen に写し、Pi 5 で configure を cross として流す（tools/port/monocs-cc）。make で、足りない関数がないこと
#      （つながること）も確かめる。元の版・api.def・monocs-cc・このスクリプトが同じなら作り直さない
#   2. OUT に、使う .c・.h と、make が作った builtin.inc・config.h など、compile_flags.txt、COPYING を集める
# 使い方: sh tools/jq/mkjq.sh [OUT]（既定 build/jq）
set -e
cd "$(dirname "$0")/../.."
R=$(pwd)
OUT=${1:-build/jq}
G=build/jq-gen
for m in jq oniguruma; do
    [ -f "third_party/$m/configure.ac" ] || { echo "$0: third_party/$m がない（git submodule update --init third_party/$m）" >&2; exit 1; }
done
# jq が指す版の Oniguruma か（jq を新しくしたら、一緒に上げる）
O=$(git -C third_party/oniguruma rev-parse HEAD)
[ "$(git -C third_party/jq ls-tree HEAD vendor/oniguruma | awk '{print $3}')" = "$O" ] ||
    { echo "$0: third_party/oniguruma は、jq が指す版（git -C third_party/jq ls-tree HEAD vendor/oniguruma）と違う" >&2; exit 1; }
[ -f build/monocs-root/usr/include/pthread.h ] || sh tools/port/sysroot.sh

KEY=$( (git -C third_party/jq rev-parse HEAD; echo "$O"; cat os/api/api.def tools/jq/mkjq.sh tools/port/monocs-cc) | sha256sum | cut -c1-16)
if [ "$(cat "$G/stamp" 2>/dev/null)" != "$KEY" ]; then
    rm -rf "$G"
    mkdir -p "$G/vendor/oniguruma"
    git -C third_party/jq archive --format=tar HEAD | tar xf - -C "$G"
    git -C third_party/oniguruma archive --format=tar HEAD | tar xf - -C "$G/vendor/oniguruma"
    # 版は git のタグから（写しには .git がないので、jq の scripts/version を、答えだけのものに）
    V=$(git -C third_party/jq describe --tags --match 'jq-*' HEAD 2>/dev/null | sed 's/^jq-//')
    printf '#!/bin/sh\necho "%s"\n' "${V:-unknown}" > "$G/scripts/version"
    (cd "$G" && autoreconf -fi > autoreconf.log 2>&1) || { echo "$0: autoreconf failed ($G/autoreconf.log)" >&2; exit 1; }
    (cd "$G" && ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu CC="$R/tools/port/monocs-cc" \
        CFLAGS="-std=gnu17" --with-oniguruma=builtin --disable-docs --disable-maintainer-mode --disable-shared \
        --enable-static --disable-dependency-tracking --prefix=/usr > configure.log 2>&1) ||
        { echo "$0: configure failed ($G/configure.log)" >&2; exit 1; }
    make -C "$G" -j4 > "$G/make.log" 2>&1 ||
        { echo "$0: make failed ($G/make.log)" >&2; grep -E "error:|undefined ref" "$G/make.log" | head >&2; exit 1; }
    echo "$KEY" > "$G/stamp"
fi

rm -rf "$OUT"
N=vendor/oniguruma
mkdir -p "$OUT/src" "$OUT/vendor/decNumber" "$OUT/$N/src"
cp "$G"/src/*.h "$G"/src/builtin.inc "$OUT/src/"
echo '#define JQ_CONFIG "--with-oniguruma=builtin"' > "$OUT/src/config_opts.inc"     # make のものには、ここのパスが入る
cp "$G"/vendor/decNumber/*.h "$OUT/vendor/decNumber/"
cp "$G/$N"/src/*.h "$OUT/$N/src/"
# make がコンパイルした .o のもとの .c と、その中で #include する .c（.runignore: 単独ではコンパイルしない）
(cd "$G" && find src vendor -name '*.o') | sed 's/\.o$/.c/' | while read -r f; do cp "$G/$f" "$OUT/$f"; done
for f in $(cat "$OUT/$N"/src/*.c | sed -n 's/^#include "\([a-z0-9_]*\.c\)".*/\1/p' | sort -u); do
    [ -f "$OUT/$N/src/$f" ] && continue
    cp "$G/$N/src/$f" "$OUT/$N/src/"
    echo "$N/src/$f" >> "$OUT/.runignore"
done
cp "$G/COPYING" "$OUT/"
cp "$G/$N/COPYING" "$OUT/$N/"
cp "$G/vendor/decNumber/ICU-license.html" "$OUT/vendor/decNumber/"
# configure が決めた -D（Makefile の DEFS と CPPFLAGS。1 行に 1 つ）
{
    echo '-std=gnu17'
    make -s -C "$G" -f - print-defs <<'M'
include Makefile
print-defs:
	@for d in $(DEFS) $(AM_CPPFLAGS) $(CPPFLAGS); do echo "$$d"; done
M
    printf '%s\n' -DHAVE_CONFIG_H -I. -Isrc -Ivendor -Ivendor/decNumber "-I$N/src"
} | grep -vE "^-I(\.\.|\./|/)" > "$OUT/compile_flags.txt"
if grep -q "$R" -r "$OUT"; then echo "$0: $OUT に、ここのパスが残っている" >&2; exit 1; fi
echo "$OUT: $(find "$OUT" -name '*.c' | wc -l) .c files"
