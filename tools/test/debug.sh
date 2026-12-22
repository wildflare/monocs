#!/bin/sh
# run -d のデバッガー（os/arch/aarch64/debug.c）を QEMU で試す（2026-12-04）
#   sh tools/test/debug.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
#   UPDATE=1 で期待する出力（debug/*.expect）を作り直す（中身を目で確かめてから）
# コマンドのファイルを標準入力から読ませ（run -d t.c < t.cmd > t.out）、番地を 0xADDR にして比べる。
# Ctrl-C は端末から（ループの中・usleep の中で止まる）
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/debug
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D"/*.c "$D"/*.cmd ::/root/test/
# 名前 プログラムと引数（コマンドは 名前.cmd）
run() { printf 'keys:run -d %s < %s.cmd > %s.out 2>&1; echo $? >> %s.out\\r' "$2" "$1" "$1" "$1"; }
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:test> :30' \
    "$(run t t.c)" 'until:test> :120' "$(run t2a t2.c)" 'until:test> :120' "$(run t2c 't2.c crash')" 'until:test> :120' \
    "$(run t2q t2.c)" 'until:test> :120' "$(run t3 t3.c)" 'until:test> :120' \
    'keys:run -d t2.c loop\r' 'until:(mdb) :60' 'keys:run\r' 'until:fact 24:30' 'wait:1' 'keys:\x03' 'until:(mdb) :20' \
    'keys:next\r' 'until:(mdb) :20' 'keys:p spin\r' 'until:(mdb) :20' 'keys:quit\r' 'until:test> :30' \
    'keys:run -d t2.c sleep\r' 'until:(mdb) :60' 'keys:run\r' 'until:fact 24:30' 'wait:1' 'keys:\x03' 'until:(mdb) :20' \
    'keys:bt\r' 'until:(mdb) :20' 'keys:quit\r' 'until:test> :30' \
    'keys:sync; echo sync""-done\r' 'until:sync-done:30' 'rawtail:20000' > "$T/log" 2>&1 || true
python3 -c "import ast,sys
for l in open(sys.argv[1], errors='replace'):
    if l.startswith(\"b'\") or l.startswith('b\"'): sys.stdout.write(ast.literal_eval(l.strip()).decode(errors='replace').replace('\r', ''))
    elif 'TIMEOUT' in l: sys.stdout.write(l)" "$T/log" > "$T/screen"
fail=0
for n in t t2a t2c t2q t3; do
    mcopy -o -i "$P" "::/root/test/$n.out" "$T/$n.out" 2>/dev/null || { echo "NG   $n: no output"; fail=1; continue; }
    # 番地は 0xADDR に。例外の表示（レジスタ）は比べない
    # 関数の中の位置（コンパイラで変わる）と、t の sq に入ったときの r（まだ代入していない）も比べない
    tr -d '\r' < "$T/$n.out" | sed -E 's/0x[0-9a-f]{5,16}/0xADDR/g; s/^(  at [a-z]+\+0x)[0-9a-f]+/\1OFF/' |
        sed '/^\*\*\* exception/,/^ x30/d; '"$([ $n = t ] && echo '0,/^r = /s/^r = .*/r = ?/')" > "$T/$n.got"
    if [ -n "${UPDATE:-}" ]; then
        cp "$T/$n.got" "$D/$n.expect"
        echo "updated $n.expect"
    elif diff -u "$D/$n.expect" "$T/$n.got" > "$T/$n.diff"; then
        echo "ok   $n"
    else
        echo "NG   $n"; cat "$T/$n.diff"; fail=1
    fi
done
# 端末から Ctrl-C: ループの中と usleep の中
c() { grep -c "$1" "$T/screen" || true; }
if [ "$(c 'Program received Ctrl-C.')" = 2 ] && [ "$(c '^loop at t2.c:11')" = 1 ] && [ "$(c '^nap at t2.c:1[56]')" = 1 ] &&
   [ "$(c '^\$1 = [1-9]')" = 1 ] && [ "$(c 'in main at t2.c:25')" = 1 ] && [ "$(c 'program killed')" = 2 ] &&
   [ "$(c TIMEOUT)" = 0 ]; then
    echo "ok   Ctrl-C"
else
    echo "NG   Ctrl-C"; sed -n '/run -d t2.c loop/,$p' "$T/screen"; fail=1
fi
[ $fail = 0 ] && echo "debug: ok"
exit $fail
