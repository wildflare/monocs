#!/bin/sh
# 端末を付けて頼まれた行（ssh -t）が、Linux の端末と同じに見えること（os/kernel/ttydev.c）。QEMU。sshd の代わりは ttysvc.c
#   sh tools/test/sshexec/qemu.sh [KERNEL]   （先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/sshexec
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cc -Wall -o "$T/ttyprobe" "$D/ttyprobe.c"
{ python3 "$D/ttyrun.py" local "$T/ttyprobe"; printf 'P: in notty\nP: out notty\nS: status 0\n'; } > "$T/want"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/ttyprobe.c" "$D/ttysvc.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' 'keys:cd /root/test && make ttyprobe && echo made""-1\r' \
    'until:made-1:120' 'keys:svc start ttysvc.c; sleep 1; echo started""-1\r' 'until:started-1:30' 'wait:12' \
    'keys:echo console""-ok; echo done""-1\r' 'until:done-1:30' 'rawtail:3000' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/tty.out "$T/raw" || { echo "NG: 出力がない"; tail -20 "$T/log"; exit 1; }
# 行の終わりは、端末なら CR LF、端末でなければ LF
[ "$(grep -ac "^P: .*$(printf '\r')\$" "$T/raw")" = 16 ] || { echo "NG: 端末の行の終わりが CR LF でない"; fail=1; }
grep -a '^P: \|^S: ' "$T/raw" | tr -d '\r' > "$T/got"
grep -aq 'console-ok' "$T/log" || { echo "NG: 終わった後のコンソール"; fail=1; }
diff "$T/want" "$T/got" && [ -z "${fail:-}" ] && echo "ok: ssh -t の行の端末 = Linux（$(wc -l < "$T/want") 行）"
