#!/bin/sh
# FILE ごとの鍵の表（os/kernel/lock.c）を使い切っても・閉じずに終わるアプリを繰り返しても、コアどうしが待ち合って止まらないこと。QEMU
#   sh tools/test/filelock/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R"/tools/test/filelock/*.c ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:run mix.c; mem | sed -n /FILE.locks/p\r' 'until:mix bad:90' \
    'keys:for i in 1 2 3; do run leave.c; done; run hold40.c; mem | sed -n /FILE.locks/p; run mix.c; echo filelock""-end\r' \
    'until:filelock-end:90' 'rawtail:60000' > "$T/log" 2>&1 || true
python3 -c "import ast,re,sys
for l in open(sys.argv[1], errors='replace'):
    if l.startswith(\"b'\") or l.startswith('b\"'): sys.stdout.write(re.sub(r'[^\n]*\x1b\[K', '', ast.literal_eval(l.strip()).decode(errors='replace')).replace('\r', '\n'))
    elif 'TIMEOUT' in l: sys.stdout.write(l)" "$T/log" | grep -a "^left\|^mix bad\|^hold\|FILE locks:\|TIMEOUT\|^filelock-end" > "$T/got" || true
cat "$T/got"
fail=0
[ "$(grep -c '^mix bad 0' "$T/got")" = 3 ] || { echo "NG: mix"; fail=1; }
[ "$(grep -c '^left 8' "$T/got")" = 3 ] || { echo "NG: leave"; fail=1; }
[ "$(grep -c '^hold bad 0' "$T/got")" = 1 ] || { echo "NG: hold40"; fail=1; }
[ "$(grep -c '^filelock-end' "$T/got")" = 1 ] || { echo "NG: 止まった"; fail=1; }
[ "$(grep -o 'FILE locks: [0-9]*' "$T/got" | sort -u | wc -l)" = 1 ] || { echo "NG: 鍵が返っていない"; fail=1; }
[ $fail = 0 ] && echo "filelock: ok"
exit $fail
