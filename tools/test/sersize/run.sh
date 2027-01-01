#!/bin/sh
# シリアルの端末の大きさの変更が、アプリ（SIGWINCH）と ls の幅に伝わるか。キーが混ざらず、失われないか（size.c）
#   sh tools/test/sersize/run.sh [KERNEL]   （先に make sdimage。QEMU を 2 つ同時に使う）
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
start() {   # 名前、残りは STEP
    n=$1; shift
    cp "$R/build/sdcard.img" "$T/$n.img"; P="$T/$n.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$R/tools/test/sersize/size.c" ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/$n.img" 40 100 'until:/> :120' \
        'keys:cd /root/test; cc -o size size.c; ./size\r' 'until:size 40 100:120' "$@" rawtail:200000 > "$T/$n.log" 2>&1
    mcopy -n -i "$P" ::/root/test/size.txt "$T/$n.txt" || tail -5 "$T/$n.log"
}
start yes wait:1.5 resize:30:90 'until:size 30 90:90' keys:abc 'keys:\x1b' wait:1 'keys:\x1b[A' resize:31:60 'until:size 31 60:30' wait:2 \
    'keys:0123456789012345678901234567890123456789q' 'until:size-end:10' resize:31:50 wait:1.5 'keys:echo; ls /usr/bin; echo ls""-end\r' 'until:ls-end:10' &
(export NO18=1; start no wait:5 resize:30:90 wait:2 'keys:abcq' 'until:size-end:10') &
wait
python3 - "$T" <<'P'
import sys, re
T = sys.argv[1]; bad = 0
def check(name, ok, info=''):
    global bad
    bad += not ok
    print('ok:' if ok else 'NG:', name, '' if ok else info)
want = ['size 40 100', 'size 30 90'] + ['key %02x' % c for c in b'abc\x1b\x1b[A'] + ['size 31 60'] + ['key %02x' % c for c in b'0123456789' * 4]
got = open(T + '/yes.txt').read().split('\n')[:-1]
check('sizes and keys arrive in order', got == want, got)
raw = eval(open(T + '/yes.log').read().split('\n')[-2])
ls = raw[raw.rindex(b'ls /usr/bin'):raw.rindex(b'ls-end')]
w = max(len(re.sub(rb'\x1b\[[0-9;?]*[A-Za-z]', b'', l).rstrip()) for l in ls.split(b'\r\n')[1:])
check('ls follows the new width', 25 < w <= 50, w)
got = open(T + '/no.txt').read().split('\n')[:-1]
check('a terminal without an answer: keys are fine', got == ['size 40 100', 'key 61', 'key 62', 'key 63'], got)
raw = eval(open(T + '/no.log').read().split('\n')[-2])
n = raw.count(b'\x1b[18t')
check('and it is asked only 3 times', n == 3, n)
print('NG: sersize' if bad else 'ok: sersize')
sys.exit(bad != 0)
P
