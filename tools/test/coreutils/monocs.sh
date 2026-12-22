#!/bin/sh
# 同じ試験（cases/*.txt）を QEMU の Monocs のシェルで動かし、GNU の本物（Pi 5）と標準出力・終了の値を比べる。
#   sh tools/test/coreutils/monocs.sh [KERNEL]   （先に make sdimage）
# Monocs のシェルにない bash の書き方（<<< $'..' & PIPESTATUS など）、Monocs にないコマンド（od md5sum）、
# FAT と Linux で結果が違うもの（du の既定の大きさ、日時、$PWD）を使う行は飛ばす。nc・ss は実機で確かめる
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/coreutils
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
export LC_ALL=C.UTF-8 TZ=UTC
skip='<<<|\$'"'"'|&|PIPESTATUS|\bod\b|md5sum|\$PWD|-newer|-mtime|sh -c|nosuchcommand|kill|wait|\[\[ |tee -a f|hostname|find d -size'
mkdir -p "$T/fix" "$T/exp" "$T/mon" "$T/bin"
# awk の行は、同じソースを Pi 5 の gcc で作った The One True Awk と比べる（Monocs への移し方の確かめ）
sh "$R/tools/awk/mkawk.sh" "$T/awksrc" && gcc -O2 -w -o "$T/bin/awk" "$T"/awksrc/*.c -lm || exit 1
(cd "$T/fix" && sh "$D/fixture.sh")
n=0
: > "$T/run.sh"
: > "$T/lines"
for f in "$D"/cases/*.txt; do
    name=$(basename "$f" .txt)
    case "$name" in nc|ss) continue ;; esac
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in '# Monocs では違う'*) break ;; ''|'#'*) continue ;; esac
        if printf '%s\n' "$line" | grep -Eq "$skip"; then continue; fi
        if [ "$name" = du ] && ! printf '%s\n' "$line" | grep -q -- '-b\|--apparent'; then continue; fi
        if [ -f "$D/cases/$name.expect" ]; then
            WANT="$line" awk 'BEGIN{p=0} /^=== /{p=(substr($0,5)==ENVIRON["WANT"]); next} p' "$D/cases/$name.expect" > "$T/exp/$n"
        else
            rm -rf "$T/w"; cp -r "$T/fix" "$T/w"
            (cd "$T/w" && PATH="$T/bin:$PATH" timeout 20 bash -c "$line" > "$T/exp/$n" 2>/dev/null < /dev/null; echo "exit $?" >> "$T/exp/$n")
        fi
        printf '%s\t%s\n' "$n" "$line" >> "$T/lines"
        # Monocs のシェル: 作業用のフォルダを作り直し、行を { } でまとめて出力を取る
        printf 'rm -rf /root/ct/w; cp -r /root/ct/fix /root/ct/w; cd /root/ct/w\n{ %s\n} > /root/ct/o/%s 2> /dev/null < /dev/null; echo "exit $?" >> /root/ct/o/%s\ncd /root/ct\n' \
            "$line" "$n" "$n" >> "$T/run.sh"
        n=$((n + 1))
    done < "$f"
done
echo 'echo done-ct' >> "$T/run.sh"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/ct ::/root/ct/o 2>/dev/null
mcopy -s -i "$P" "$T/fix" ::/root/ct/
mcopy -i "$P" "$T/run.sh" ::/root/ct/run.sh
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 120 'until:/> :120' \
    'keys:sh /root/ct/run.sh > /root/ct/log 2>&1; echo all""-done\r' 'until:all-done:1500' > "$T/qemu.log" 2>&1
mcopy -s -i "$P" ::/root/ct/o "$T/mon/" 2>/dev/null
pass=0 fail=0
while IFS="$(printf '\t')" read -r k line; do
    if [ -f "$T/mon/o/$k" ] && cmp -s "$T/exp/$k" "$T/mon/o/$k"; then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        echo "DIFF: $line"
        diff "$T/exp/$k" "$T/mon/o/$k" 2>&1 | head -10
    fi
done < "$T/lines"
echo "coreutils on Monocs: $pass ok, $fail diff"
[ $fail = 0 ]
