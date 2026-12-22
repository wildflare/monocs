#!/bin/sh
# os/libc の regcomp.c・regexec.c を Linux で glibc と比べる（検査付き）。  sh tools/libc/test_regex.sh [回数 [種]]
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# picolibc の regex.h は mine.c だけが読む（test.c は glibc のもの）
mkdir "$T/pico"
sed 's/#include <sys\/cdefs.h>//' "$(find "$R/third_party/picolibc/libc/include" -name regex.h)" > "$T/pico/regex.h"
CF="-std=gnu2x -O1 -g -Wall -Wextra -Wno-clobbered -fsanitize=address,undefined -fno-sanitize-recover=undefined"
gcc $CF -I"$T/pico" -c -o "$T/mine.o" "$R/tools/libc/regex/mine.c"
gcc $CF -o "$T/test" "$R/tools/libc/regex/test.c" "$T/mine.o"
ASAN_OPTIONS=detect_leaks=0 "$T/test" "$@"
