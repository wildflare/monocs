#!/bin/sh
# 大きなコンパイルの後でも、アプリが空きのほとんどを 1 回で確保できるか（os/kernel/reclaim.c。QEMU。先に make sdimage）
#   sh tools/test/reclaim/run.sh [KERNEL]
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "${SD:-$R/build/sdcard.img}" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null; mcopy -i "$P" "$R/tools/test/reclaim/big.c" ::/root/test/
echo 'int main(void) { *(volatile int *)0 = 1; }' > "$T/crash.c"; mcopy -i "$P" "$T/crash.c" ::/root/test/
echo '#include <stdio.h>
#ifdef TOO_BIG
static char b[200 << 20];
#else
#define b a
#endif
static char a['"${BSS:-380}"' << 20]; int main(void) { for (long i = 0; i < sizeof a; i += 1 << 20) a[i]++, b[i % 1000]++; return puts("bss: ok") < 0; }' > "$T/bss.c"; mcopy -i "$P" "$T/bss.c" ::/root/test/
cat > "$T/t.sh" <<'S'
cd /root/test
size() { mem | sed -n 's/.*file cache \([0-9]*\) KB.*/\1/p'; }
{
cache clear; curl -V > /dev/null; xz -V > /dev/null; ls > /dev/null
run crash.c 2> /dev/null                        # カーネルの関数名の表を読む（残るものが、広い空きに散らばらないか）
run big.c 60                                    # 足りている: キャッシュは残る
[ $(size) -gt 10000 ] && echo kept
run big.c 4000                                  # とても足りない: キャッシュを捨てても無駄なので、残る
[ $(size) -gt 10000 ] && echo kept
run big.c 380                                   # 捨てれば足りる（空きは約 452MB）
[ $(size) -lt 2000 ] && echo dropped
run big.c 380
curl -V | head -c 4; echo
cat /usr/lib/*/src/*.c /usr/lib/*/*.c > /dev/null
run bss.c                                       # 大きな配列を持つプログラム（場所は、つなぐときに取る）。1 回目で通ること
cc -o bss bss.c && curl -V > /dev/null; cat /usr/lib/*/src/*.c /usr/lib/*/*.c > /dev/null
./bss                                           # 実行ファイルでも
run -DTOO_BIG bss.c                             # どうしても足りないものは、1 回だけ知らせる
} > out.txt 2>&1
S
mcopy -i "$P" "$T/t.sh" ::/root/test/
python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:sh /root/test/t.sh; sync; echo reclaim""-end\r' 'until:reclaim-end:400' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/" && sed 's/.*\x1b\[K//' "$T/out.txt" | sed 's/ ([0-9]* bytes)//' | tr '\n' ' ' > "$T/got"
if [ "$(cat "$T/got")" = "compile cache cleared big: ok kept big: no memory kept big: ok dropped big: ok curl bss: ok bss: ok link error: out of memory " ]; then echo "reclaim: ok"; else echo "NG: $(cat "$T/got")"; exit 1; fi
