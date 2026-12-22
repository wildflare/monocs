#!/bin/sh
# IPv6 のアドレスの文字列との変換（os/libc/inet6.c）を glibc と比べる（検査付き。Linux で）: sh tools/libc/test_inet6.sh [SEED]
set -e
cd "$(dirname "$0")/../.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=gnu2x -O2 -g -Wall -Wextra -fsanitize=address,undefined -o "$T/t" tools/libc/test_inet6.c os/libc/inet6.c
"$T/t" "${1:-1}"
