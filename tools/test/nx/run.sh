#!/bin/sh
# データの実行禁止と、機械語・定数の書き込み禁止（tools/test/nx/nx.c。2026-12-26）
#   sh tools/test/nx/run.sh [KERNEL|hw]    （既定は標準の slimcc 版を QEMU で。先に make sdimage。hw は実機、NOS_HOST）
# （定数の const は比べない: Linux では、GNU ld が機械語と同じ区画に置くので実行できる。Monocs ではできない）
# どこの番地なら実行でき、どこなら例外（139）かが Linux と同じこと。PROT_EXEC の後のアプリでは、また禁止に戻ること
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/nx
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
MODES="heap mmap-exec heap mprotect heap mmap stack data bss tls thread w-data w-code w-data w-literal w-const w-names w-data o-after u-big o-before o-wild o-wild2 o-hole u-malloc u-big w-data"
gcc -w -o "$T/nx" "$D/nx.c" -lpthread
for m in $MODES; do r=0; o=$( (ulimit -c 0; "$T/nx" $m) 2>/dev/null) || r=$?; echo "$m $r $o"; done > "$T/linux.txt" 2>/dev/null
# 記録（dmesg）は、試験を始めた後の行だけを数える（輪なので、古い行は消えていく）
{
    echo "cd /root/test; cc -o nx nx.c; t=\$(dmesg | tail -n 1 | cut -c2-13)"
    echo "for m in $MODES; do o=\$(./nx \$m 2>/dev/null); echo \"\$m \$? \$o\"; done > out.txt"
    echo 'dmesg | awk -v t="$t" "substr(\$0, 2, 12) + 0 > t + 0" > log.txt'
    for w in 'tried to run data as code' 'write to read-only memory' 'no memory there'; do echo "grep -c '$w' log.txt"; done | sed '1s/$/ > n.txt/; 2,$s/$/ >> n.txt/'
} > "$T/t.sh"
if [ "$1" = hw ]; then
    n() { python3 "$R/tools/uart/nos.py" "$@"; }
    n push "$D/nx.c" /root/test/nx.c > /dev/null; n push "$T/t.sh" /root/test/t.sh > /dev/null
    n cmd ' sh /root/test/t.sh' > /dev/null 2>&1; n cmd ' cat /root/test/out.txt' | tr -d '\r' | grep . > "$T/out.txt"
    n cmd ' cat /root/test/n.txt' | tr -d '\r' > "$T/n.txt"; n cmd ' rm -r /root/test' > /dev/null
else
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -i "$P" "$D/nx.c" "$T/t.sh" ::/root/test/
    python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
        'keys:sh /root/test/t.sh; sync; echo nx""-ok\r' 'until:nx-ok:120' > "$T/log" 2>&1 || true
    mcopy -n -i "$P" ::/root/test/out.txt ::/root/test/n.txt "$T/"
fi
sed 's/ *$//' "$T/linux.txt" > "$T/a"; sed 's/ *$//' "$T/out.txt" > "$T/b"
diff "$T/a" "$T/b" && echo "ok: nx = Linux ($(wc -l < "$T/a") 行)" || { echo "NG: nx"; exit 1; }
[ "$(tr "\n" " " < "$T/n.txt")" = "9 4 5 " ] && echo "ok: 例外の説明" || { echo "NG: 例外の説明"; exit 1; }
