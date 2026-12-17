#!/bin/sh
# xz・zstd のコマンドと tar の .tar.xz・.tar.zst を、Linux（Pi 5 の xz・zstd）と Monocs（QEMU）で比べる。
#   sh tools/test/xzzst/run.sh [KERNEL]   （既定は標準の build/kslim/kernel8.img。先に make sdimage）
# 中身は script.sh（解いたものの SHA-256 と終了の値）。Monocs が作った圧縮のファイル（t9.xz・t19.zst・e.xz・e.zst）は
# 取り出して Linux の xz・zstd で解いて確かめる
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir "$T/in" "$T/lx"
cd "$T/in"
cat "$R"/os/libc/*.c | head -c 400000 > text.txt
head -c 300000 /dev/urandom > random.bin
: > empty.txt
for f in text.txt random.bin empty.txt; do xz -T1 -c $f > $f.xz; zstd -q -c $f > $f.zst; done
cp text.txt.xz bad.xz; printf 'XXXX' | dd of=bad.xz bs=1 seek=3000 conv=notrunc 2>/dev/null
cp text.txt.zst bad.zst; printf 'XXXX' | dd of=bad.zst bs=1 seek=3000 conv=notrunc 2>/dev/null
head -c 20000 text.txt.xz > cut.xz; head -c 20000 text.txt.zst > cut.zst
mkdir -p pkg/a/b; cp "$R"/bin/*.c pkg/a/; cp random.bin pkg/a/b/; : > pkg/empty
tar -cf pkg.tar pkg; xz -T1 -c pkg.tar > pkg.tar.xz; zstd -q -c pkg.tar > pkg.tar.zst; rm -rf pkg pkg.tar
cp "$R/tools/test/xzzst/script.sh" .
cp -r "$T/in/." "$T/lx/"
(cd "$T/lx" && sh script.sh > "$T/linux.txt" 2>&1)
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -s -i "$P" "$T"/in/* ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:xz -V > /dev/null; zstd -V > /dev/null; tar --help 2> /dev/null; echo bu""ilt\r' 'until:built:1500' \
    'keys:sh script.sh > out.txt 2>&1; echo st""-ok\r' 'until:st-ok:600' > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
fail=0
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: xz・zstd・tar = Linux ($(wc -l < "$T/linux.txt") 行)"
else echo "DIFF: xz・zstd (< Linux, > Monocs)"; cat "$T/d"; tail -20 "$T/qemu.log"; fail=1; fi
for f in t9.xz t19.zst e.xz e.zst; do
    mcopy -n -i "$P" ::/root/test/$f "$T/$f" 2>/dev/null || { echo "NG: $f がない"; fail=1; continue; }
    case $f in *.xz) xz -dc "$T/$f" > "$T/dec" ;; *) zstd -q -dc "$T/$f" > "$T/dec" ;; esac || { echo "NG: $f を Linux で解けない"; fail=1; continue; }
    case $f in t*) cmp -s "$T/dec" "$T/in/text.txt" ;; *) cmp -s "$T/dec" "$T/in/empty.txt" ;; esac \
        && echo "ok: Monocs の $f を Linux で解いて一致" || { echo "NG: $f の中身"; fail=1; }
done
exit $fail
