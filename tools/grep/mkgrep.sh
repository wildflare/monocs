#!/bin/sh
# grep（FreeBSD のもの。third_party/grep）を、Monocs の /usr/bin/grep に入れるフォルダにする（build/grep）。
# third_party/grep は書き換えない。port.h と、読むだけで使っていない bzlib.h・zlib.h の空のものを足す。
#   sh tools/grep/mkgrep.sh [OUT]           既定 build/grep
#   sh tools/grep/mkgrep.sh -linux PROG     Linux で試すプログラム（正規表現は os/libc のもの）
set -eu
cd "$(dirname "$0")/../.."
if [ "${1:-}" = -linux ]; then
    T=$(mktemp -d)
    trap 'rm -rf "$T"' EXIT
    sh tools/grep/mkgrep.sh "$T/src"
    mkdir "$T/pico"
    sed 's/#include <sys\/cdefs.h>//; s/__restrict_arr/restrict/; s/__picolibc_export//; s/^_[A-Z]*_STD_C$//' \
        third_party/picolibc/libc/include/regex.h > "$T/pico/regex.h"
    gcc -std=gnu23 -D_GNU_SOURCE -O2 -w -include "$T/src/port.h" -I"$T/src" -I"$T/pico" -Ios/libc -o "$2" "$T"/src/*.c \
        os/libc/regparse.c os/libc/regcomp.c os/libc/regexec.c
    exit 0
fi
OUT=${1:-build/grep}
rm -rf "$OUT"
mkdir -p "$OUT"
for f in file.c grep.c queue.c util.c grep.h LICENSE; do
    cp "third_party/grep/$f" "$OUT/"
done
cp tools/grep/port.h "$OUT/"
: > "$OUT/bzlib.h"
: > "$OUT/zlib.h"
printf '%s\n' -D_GNU_SOURCE -include port.h -I. > "$OUT/compile_flags.txt"
