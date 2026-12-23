#!/bin/sh
# 乱数で作った BASIC のプログラム（native_test.py）を Monocs で動かし、インタプリタだけのときと、C に直したときの出力を比べる
#   sh tools/test/basic/monocs.sh [KERNEL|hw] [本数 [種]]     KERNEL は既定で標準の slimcc 版（QEMU。先に make sdimage）
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
K=${1:-$R/build/kslim/kernel8.img}; N=${2:-25}; SEED=${3:-1}
python3 "$R/tools/test/basic/native_test.py" --write "$T/progs" "$N" "$SEED"
cat > "$T/progs/run.sh" <<'S'
export BASIC_GRAPHICS=none
cd "$1"
n=0; bad=0; unused=0
for f in t*.bas; do
    BASIC_COMPILE=0 basic $f > a.out 2>&1 < /dev/null; echo "rc $?" >> a.out
    rm -f prog.c
    BASIC_DUMP=prog.c BASIC_COMPILE=1 basic $f > b.out 2>&1 < /dev/null; echo "rc $?" >> b.out
    [ -s prog.c ] || unused=$((unused+1))
    n=$((n+1)); cmp a.out b.out || { bad=$((bad+1)); echo "NG: $f"; }
done
echo "basic: $n programs, $bad differ, $unused not compiled, done"
S
if [ "$K" = hw ]; then
    python3 "$R/tools/uart/nos.py" cmd ' rm -rf /tmp/basicprogs' > /dev/null       # 前の回のプログラムを残さない
    python3 "$R/tools/uart/nos.py" pushdir "$T/progs" /tmp/basicprogs > /dev/null
    python3 "$R/tools/uart/nos.py" cmd ' sh /tmp/basicprogs/run.sh /tmp/basicprogs' > "$T/log" 2>&1
else
    cp "$R/build/sdcard.img" "$T/sd.img"
    mmd -i "$T/sd.img@@1048576" ::/root/test
    mcopy -o -i "$T/sd.img@@1048576" "$R"/bin/basic/*.[ch] ::/usr/bin/basic/       # 今のソースで
    mcopy -s -i "$T/sd.img@@1048576" "$T/progs" ::/root/test/
    python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 300 -- 'sh /root/test/progs/run.sh /root/test/progs' > "$T/log" 2>&1
fi
grep -aE "NG|differ|basic: |error" "$T/log"
grep -aq "basic: $N programs, 0 differ, 0 not compiled" "$T/log" && echo "ok: basic（Monocs）" || { tail -20 "$T/log"; exit 1; }
