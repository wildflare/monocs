#!/bin/sh
# メモリの中の一時ファイル（/dev/tmp。os/fs/memfile.c）が、Linux のふつうのファイルと同じに動くか。パイプ・popen・16MB を超えて
# SD カードに逃がすところも。終わった後に何も残らないか（2026-12-29）
#   sh tools/test/memfile/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/memfile
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
gcc -w -O1 -o "$T/mf" "$D/mf.c"
(cd "$T"; ./mf "$T" big > linux.txt 2>&1; bash "$D/lines.sh" >> linux.txt 2>&1)
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null
mcopy -i "$P" "$D/mf.c" "$D/lines.sh" "$R/tools/test/leak/killed.c" ::/root/test/
timeout 200 python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 150 -- 'cd /root/test' \
    'run mf.c /dev/tmp big > out.txt 2>&1; sh lines.sh >> out.txt 2>&1; ls -a /tmp > left.txt' > "$T/log" 2>&1
for f in out left; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || : > "$T/$f.txt"; done
fail=0
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "ok: /dev/tmp とパイプ = Linux ($(wc -l < "$T/out.txt") 行)"
else echo "NG (< Linux, > Monocs)"; head -20 "$T/d"; tail -5 "$T/log"; fail=1; fi
grep mix "$T/out.txt"
if grep -q -e '\.mem' -e '\.pipe' -e '\.sub' "$T/left.txt" || ! [ -s "$T/left.txt" ]; then echo "NG: /tmp に残った"; cat "$T/left.txt"; fail=1; fi
exit $fail
