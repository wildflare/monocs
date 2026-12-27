#!/bin/sh
# MicroPython の公式の試験（tests/。Linux 版で通るもの約 980 個）を、同じ設定の Linux 版と Monocs で流して、出力と終了の値を
# 比べる。先に LINUX=1 sh tools/port/micropython.sh と make sdimage
#   sh tools/test/micropython/run.sh [KERNEL|hw] [NAME...]
#     既定は標準の slimcc 版を QEMU 3 つで。hw は NOS_HOST の実機（/root/apps/micropython を先に送っておく）。
#     NAME は試験の名前の一部（例: thread/ basics/int）。KEEP=DIR で出力を残す
# REPL の試験（cmdline/repl_*）は端末が要るので、tools/test/micropython/repl.py で
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/micropython; export LC_ALL=C.UTF-8
K=${1:-$R/build/kslim/kernel8.img}; [ $# -gt 0 ] && shift
SRC=$R/build/port/src/micropython
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 "$D/split.py" "$SRC" "$T" "$([ "$K" = hw ] && echo 1 || echo 3)" "$@"
cp "$D/part.sh" "$T/t/"
for p in "$T"/t/list.*; do
    (cd "$T/t"; sh part.sh "$T/t" "$R/build/port/micropython-linux" "$p" > "$T/linux.${p##*.}" 2>&1) &
done
wait
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    $N pushdir "$T/t" /tmp/mpt > /dev/null
    $N --timeout 900 cmd 'cd /tmp/mpt; sh part.sh /tmp/mpt micropython ./list.0 > o.txt 2>&1; echo end' > /dev/null
    $N cmd 'cat /tmp/mpt/o.txt' | tr -d '\r' > "$T/monocs.0"
else
    # 64MB のイメージでは、コンパイルの結果（約 10MB）を保存する空きが足りないので、128MB に写す
    mkdir "$T/files"; mcopy -s -i "$R/build/sdcard.img@@1048576" '::/*' "$T/files/"
    truncate -s 128M "$T/sd.img"; echo "start=2048, type=c" | /usr/sbin/sfdisk --quiet "$T/sd.img"
    /usr/sbin/mkfs.vfat -F 32 --offset 2048 "$T/sd.img" 130048 > /dev/null; P="$T/sd.img@@1048576"
    mcopy -s -i "$P" "$T"/files/* ::/; rm -rf "$T/files"
    mmd -i "$P" ::/root/test ::/root/apps 2>/dev/null || true
    mcopy -s -i "$P" "$R/build/port/micropython-monocs" ::/root/apps/micropython
    mcopy -s -i "$P" "$T/t" ::/root/test/t
    # 初めの 1 回のコンパイルは 1 度だけ（キャッシュごと写す）
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' \
        'keys:micropython -c "print(1)"; sync; echo re""ady\r' 'until:ready:300' > "$T/log" 2>&1
    for p in "$T"/t/list.*; do
        n=${p##*.}; cp "$T/sd.img" "$T/sd$n.img"
        (python3 "$R/tools/test/qterm.py" "$K" "$T/sd$n.img" 40 160 'until:/> :120' \
            "keys:micropython -c \"pass\"; cd /root/test/t; sh part.sh /root/test/t micropython ./list.$n > /root/test/o.txt 2>&1; echo al\"\"l-end\\r" \
            'until:all-end:1500' >> "$T/log$n" 2>&1 || true
         mcopy -n -i "$T/sd$n.img@@1048576" ::/root/test/o.txt "$T/monocs.$n" || cat "$T/log$n") &
    done
    wait
fi
r=0; python3 "$D/compare.py" "$T" || r=1
[ -z "${KEEP:-}" ] || { mkdir -p "$KEEP"; cp "$T"/linux.* "$T"/monocs.* "$KEEP/"; }
exit $r
