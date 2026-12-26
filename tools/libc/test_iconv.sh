#!/bin/sh
# lib/iconv/iconv.c を glibc の iconv とすべての文字で比べる（Linux。GCC の検査付き。約 1 分）
#   sh tools/libc/test_iconv.sh [乱数の種]
# 名前（別名と小文字）、すべての符号の 1・2・3 バイトの列を読む、すべての文字を書く、乱数の文字列を
# いろいろな組み合わせ・小さな出力・//IGNORE で。iconv_table.h を作り直したら（tools/gen_iconv.c）流す
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -O2 -Wall -Wextra -fsanitize=address,undefined -o "$T/test_iconv" "$R/tools/libc/test_iconv.c"
ASAN_OPTIONS=detect_leaks=0 "$T/test_iconv" - "${1:-12345}" > "$T/log" 2>&1 || { grep -v ': ok$' "$T/log" | head -40; exit 1; }
tail -1 "$T/log"
