#!/bin/sh
# os/libc/fts.c を Linux で glibc と比べる（検査付き）
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
trap 'chmod 755 "$T/w/noread"; rm -rf "$T"' EXIT
mkdir "$T/w" "$T/w/noread"; chmod 0 "$T/w/noread"
gcc -std=gnu23 -g -O1 -Wall -Wextra -Wno-cast-function-type -fsanitize=address,undefined -DFTS_LINUX_TEST -c -o "$T/fts.o" "$R/os/libc/fts.c"
gcc -std=gnu23 -g -O1 -Wall -Wextra -fsanitize=address,undefined -o "$T/test" "$R/tools/libc/test_fts.c" "$T/fts.o"
cd "$T/w"; sh "$R/tools/test/coreutils/fixture.sh"
"$T/test"
