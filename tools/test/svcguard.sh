#!/bin/sh
# 止まる・落ちるサービスを、そのサービスだけ止めて、ほかのサービスは動き続けること（os/kernel/svc.c の見張り）。QEMU
#   sh tools/test/svcguard.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$R/tools/test/svcguard/bad.c" "$R/tools/test/svcguard/ok.c" "$R/tools/test/svcguard/hold.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:svc start ok.c; svc start bad.c poll; sleep 7; svc\r' 'until:app cores:60' \
    'keys:svc start bad.c crash; sleep 1; svc\r' 'until:app cores:60' \
    'keys:svc start bad.c start; svc\r' 'until:app cores:60' \
    'keys:svc start bad.c stop; svc stop bad; svc\r' 'until:app cores:60' \
    'keys:svc start bad.c lock; sleep 9; svc; sleep 6; svc; echo lock""-done\r' 'until:lock-done:60' \
    'keys:svc start bad.c wait; sleep 1; run hold.c; sleep 1; svc; svc stop bad; echo wait""-done\r' 'until:wait-done:90' \
    'keys:svc stop ok; echo done""-1\r' 'until:done-1:30' 'rawtail:30000' > "$T/log" 2>&1 || true
# rawtail は送られたバイト列を Python の bytes の形で 1 行に出すので、文字に戻してから行で見る。混んだときに出る
# 「compiling …」の表示は、消す印（ESC [ K）までを除く（残すと、知らせの行の頭に付いて見落とした）
python3 -c "import ast,re,sys
for l in open(sys.argv[1], errors='replace'):
    if l.startswith(\"b'\") or l.startswith('b\"'): sys.stdout.write(re.sub(r'[^\n]*\x1b\[K', '', ast.literal_eval(l.strip()).decode(errors='replace')).replace('\r', ''))
    elif 'TIMEOUT' in l: sys.stdout.write(l)" "$T/log" | grep -a "^svc: bad\|ok polled\|^  bad \|^  ok \|done-1\|hold done\|TIMEOUT" > "$T/got" || true
cat "$T/got"; [ -n "${KEEP:-}" ] && cp "$T/log" "$KEEP"
fail=0
n() { grep -c "$1" "$T/got" || true; }
[ "$(n 'svc: bad did not return for 5 seconds at service_\(poll\|start\|stop\)+0x[0-9a-f]* (bad.c:14)')" = 4 ] || { echo "NG: poll・start・stop・ロックの後の時間切れが 4 回でない"; fail=1; }
# ロックを 7 秒持つもの: 外した後に止める（外した直後のカーネルの中か、その後の spin のどちらでもよい）
[ "$(n 'svc: bad did not return for 5 seconds at service_poll+0x[0-9a-f]* (bad.c:14)')" = 2 ] || { echo "NG: ロックを持つ 7 秒は数えず、外してから 5 秒で spin を止める"; fail=1; }
[ "$(n 'svc: bad stopped by an exception at service_poll+0x[0-9a-f]* (bad.c:32)')" = 1 ] || { echo "NG: 例外"; fail=1; }
[ "$(n '^  bad ')" = 2 ] || { echo "NG: ロックを持っている bad が 9 秒の時点で止められた、か、ロックを待っていた bad が止められた"; fail=1; }
[ "$(n 'hold done')" = 1 ] || { echo "NG: hold.c"; fail=1; }
[ "$(n '^  ok ')" = 7 ] || { echo "NG: ok が動き続けていない"; fail=1; }
[ "$(n 'ok polled many times')" = 1 ] || { echo "NG: ok の数"; fail=1; }
[ "$(n TIMEOUT)" = 0 ] || fail=1
[ $fail = 0 ] && echo "svcguard: ok"
exit $fail
