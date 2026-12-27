#!/bin/sh
# MicroPython（ports/unix。MIT）を Monocs で動かすフォルダを作る（2026-12-27）。元のソースは書き換えず、次の 2 つだけ
# Monocs のものを使う（tools/port/micropython/）: スレッドの部分 mpthreadport.c と、設定 variant/。
# TLS は /usr/lib/mbedtls（-lmbedtls）を使う。ffi（共有ライブラリの関数を呼ぶ）はない。
#   sh tools/port/micropython.sh [OUT]    （既定 build/port/micropython-monocs。実機へは nos.py pushdir OUT /root/apps/micropython）
# 途中で Linux 版（build/port/micropython-linux。同じ設定。比べる用）も作るには LINUX=1
set -e
cd "$(dirname "$0")/../.."
R=$(pwd); export LC_ALL=C.UTF-8
OUT=${1:-build/port/micropython-monocs}
V=v1.29.0; COMMIT=0fd6c573ea815774668bbb16b8e197c8822368b2
S=build/port/src/micropython; G=$R/build/port/micropython-gen
[ -d "$S" ] || git clone -q --depth 1 -b $V https://github.com/micropython/micropython "$S"
[ "$(git -C "$S" rev-parse HEAD)" = $COMMIT ] || { echo "$0: $S が $V ではない" >&2; exit 1; }
git -C "$S" submodule update -q --init --depth 1 lib/micropython-lib lib/berkeley-db-1.xx
sh tools/port/sysroot.sh > /dev/null
[ -f build/lib/mbedtls/mbedtls/ssl.h ] || sh tools/tls/mklib.sh

rm -rf "$G"; mkdir -p "$G"
for m in . lib/micropython-lib lib/berkeley-db-1.xx; do
    git -C "$S/$m" archive --format=tar HEAD | tar xf - -C "$G/$m"
done
U=$G/ports/unix
cp tools/port/micropython/mpthreadport.c "$U/"
cp -r tools/port/micropython/variant "$U/variants/monocs"
# mbedTLS: ヘッダーは /usr/lib/mbedtls のもの、本体の .c は空のものを置いて、つなぐのは -lmbedtls
rm -rf "$G/lib/mbedtls"; mkdir -p "$G/lib/mbedtls/library"
ln -s "$R/build/lib/mbedtls" "$G/lib/mbedtls/include"
sed -n '/MBEDTLS_DIR)\/library/,/)$/p' "$G/extmod/extmod.mk" | sed -n 's/^\t\([a-z0-9_]*\.c\).*/\1/p' |
    while read -r f; do echo '/* -lmbedtls */' > "$G/lib/mbedtls/library/$f"; done
make -C "$G/mpy-cross" -j4 > "$G/mpy-cross.log" 2>&1 || { tail "$G/mpy-cross.log" >&2; exit 1; }
# 版と日付は、写しには .git がないので渡す
VER="MICROPY_GIT_TAG=$V MICROPY_GIT_HASH=$(echo $COMMIT | cut -c1-9)"
MK="VARIANT=monocs MBEDTLS_CONFIG_FILE=\\\"variants/monocs/mbedtls_config_mp.h\\\" CFLAGS_EXTRA=-Dmbedtls_strerror=mp_mbedtls_strerror"
HW="-lgpio -li2c -lspi -lpwm -lsoftuart"
env $VER make -C "$U" -j4 $MK MONOCS_HW=1 "LDFLAGS_EXTRA=-lmbedtls $HW" BUILD=build CC="$R/tools/port/monocs-cc $HW" CXX=false STRIP=true SIZE=true V=1 > "$G/make.log" 2>&1 ||
    { echo "$0: make failed ($G/make.log)" >&2; grep -aE "error:|undefined ref" "$G/make.log" | sort -u | head -40 >&2; exit 1; }
if [ -n "$LINUX" ]; then      # 比べる用の Linux 版: mbedTLS も同じソース・同じ設定で
    L=$G/mbedtls-linux; mkdir -p "$L"
    ls build/lib/mbedtls/src/*.c | xargs -P4 -I{} sh -c 'gcc -O1 -w -std=gnu17 -Ibuild/lib/mbedtls -Ibuild/lib/mbedtls/src -c {} -o "$0/$(basename {} .c).o"' "$L"
    ar rc "$L/libmbedtls.a" "$L"/*.o
    env $VER make -C "$U" -j4 $MK CWARN= "LDFLAGS_EXTRA=$L/libmbedtls.a" BUILD=build-linux > "$G/linux.log" 2>&1 || { tail -20 "$G/linux.log" >&2; exit 1; }
    cp "$U/build-linux/micropython" build/port/micropython-linux
fi

# 集める: make がコンパイルした .c（build/ の下の .o の名前から）と、ヘッダー・#include する .c
rm -rf "$OUT"; mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
(cd "$U/build" && find . -name '*.o') | sed 's/^\.\///; s/\.o$/.c/' | grep -v '^lib/mbedtls/' | while read -r f; do
    if [ -f "$U/$f" ]; then d=ports/unix/$f
    elif [ -f "$U/build/$f" ]; then d=ports/unix/build/$f
    else d=$f; fi
    mkdir -p "$OUT/$(dirname "$d")"; cp "$G/$d" "$OUT/$d"
done
mkdir -p "$OUT/ports/unix/build/genhdr"
for f in moduledefs mpversion qstrdefs.generated root_pointers; do cp "$U/build/genhdr/$f.h" "$OUT/ports/unix/build/genhdr/"; done
# 依存（.P）に出てくる残りのファイル
cat $(find "$U/build" -name '*.P' -o -name '*.d') | tr ' \\' '\n\n' | sed 's/:$//' | grep -E '\.(h|c|inc)$' | sort -u | while read -r f; do
    p=$(realpath -m --relative-to="$G" "$(cd "$U" && realpath -m "$f")")
    case $p in ../*|/*|lib/mbedtls/*) continue;; esac
    [ -f "$OUT/$p" ] || { mkdir -p "$OUT/$(dirname "$p")"; cp "$G/$p" "$OUT/$p"; case $p in *.c) echo "$p" >> "$OUT/.runignore";; esac; }
done
cp "$G/LICENSE" "$OUT/"
cp "$G/lib/micropython-lib/LICENSE" "$OUT/LICENSE.micropython-lib"        # 組み込みの Python（neopixel など）
cp "$G/lib/berkeley-db-1.xx/README.Impt.License.Change" "$OUT/lib/berkeley-db-1.xx/"
# オプション: main.c をコンパイルした行から（パスは、このフォルダからのものに）
{
    grep -a -- '-c -MD -MF build/main\.d' "$G/make.log" | head -1 | tr ' ' '\n' | sed 's/\\"/"/g' | grep -E '^-(std=|D|I)' |
        grep -v 'lib/mbedtls/include' |
        sed 's/^-I\.\.\/\.\.\/\(.*\)/-I\1/; t; s/^-I\.\.\/\.\.$/-I./; t; s/^-I\.$/-Iports\/unix/; t; s/^-I/-Iports\/unix\//'
    printf '%s\n' -lmbedtls $HW
} > "$OUT/compile_flags.txt"
if grep -rq "$R" "$OUT"; then echo "$0: $OUT に、ここのパスが残っている" >&2; exit 1; fi
echo "$OUT: $(find "$OUT" -name '*.c' | wc -l) .c files"
