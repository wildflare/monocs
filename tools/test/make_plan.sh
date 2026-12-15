#!/bin/sh
# /usr/bin/make と .monocs-plan（2026-12-15。docs/simplify.md の A2）を QEMU で確かめる。
#   sh tools/test/make_plan.sh [KERNEL]   （先に make sdimage）
# make → ./prog、Makefile を書き換えたら次の ./prog で書き直される、run DIR、環境変数で変わる・戻る、make clean の後も
# ./prog で書き直される、Makefile のないフォルダの make NAME（暗黙の規則）
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test ::/root/test/mk ::/root/test/h 2>/dev/null || true
D="$R/tools/test/make_plan"
mcopy -i "$P" "$D/Makefile1" ::/root/test/mk/Makefile
mcopy -i "$P" "$D/Makefile2" "$D/main.c" "$D/util.c" ::/root/test/mk/
mcopy -i "$P" "$D/hello.c" ::/root/test/h/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
    'keys:cd /root/test/mk && make && ./prog > /root/test/out.txt; cp Makefile2 Makefile; ./prog >> /root/test/out.txt; run /root/test/mk >> /root/test/out.txt; EXTRA_FLAGS=-DN=7 ./prog >> /root/test/out.txt; ./prog >> /root/test/out.txt; echo done""-1\r' \
    'until:done-1:600' \
    'keys:make clean; test -e .monocs-plan || echo clean >> /root/test/out.txt; ./prog >> /root/test/out.txt; cd /root/test/h && make hello && ./hello >> /root/test/out.txt; echo done""-2\r' \
    'until:done-2:600' 'keys:sync\r' 'wait:2' > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
if diff "$D/expect.txt" "$T/out.txt"; then
    echo "make_plan: ok"
else
    echo "make_plan: DIFF (< 期待, > Monocs)"; tail -40 "$T/qemu.log"; exit 1
fi
