#!/bin/sh
# QPU のアセンブラ（lib/qpu/qpu_asm*.c）を Linux で試す（GCC の検査付き）:
#   1. selftest.qasm が、前のカーネルの qputest（2026-12-15 に消した）が手で組み立てた機械語（selftest.expect）と同じ
#   2. samples/qpu_*.c のアセンブリが組み立てられる
#   3. errors.txt の誤りの文
set -e
cd "$(dirname "$0")/../.."
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -std=c2x -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ilib/qpu -o "$T/asmtest" tools/qpu/asmtest.c lib/qpu/qpu_asm*.c
ng=0
if "$T/asmtest" tools/qpu/selftest.qasm | cmp -s - tools/qpu/selftest.expect; then echo "ok: selftest.qasm = qputest"; else echo "NG: selftest.qasm"; ng=$((ng+1)); fi
for f in samples/qpu_*.c; do
    python3 - "$f" > "$T/s.qasm" <<'PY'
import re, sys
s = open(sys.argv[1]).read()
m = re.search(r'static const char \*src =\n(.*?);\n', s, re.S)
print(''.join(l.encode().decode('unicode_escape').encode('latin-1').decode('utf-8') for l in re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))), end='')
PY
    if out=$("$T/asmtest" "$T/s.qasm"); then echo "ok: $f ($(echo "$out" | wc -l) instructions)"; else echo "NG: $f: $out"; ng=$((ng+1)); fi
done
while IFS='|' read -r src want; do
    case "$src" in ''|\#*) continue;; esac
    printf '%b\n' "$src" > "$T/e.qasm"
    out=$("$T/asmtest" "$T/e.qasm" || true)
    case "$out" in *"$want"*) echo "ok: error '$want'";; *) echo "NG: '$src' gave: $out"; ng=$((ng+1));; esac
done < tools/qpu/errors.txt
[ $ng = 0 ] && echo "all ok" || { echo "$ng NG"; exit 1; }
