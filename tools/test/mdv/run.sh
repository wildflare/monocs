#!/bin/sh
# マークダウンを読む mdv（bin/mdv）の試験
#   - 続けて出した文字（sample.md → sample.expect、幅 60）
#   - 画面（view_test.py。乱数の文書とキー。Linux の gcc の検査付きで。python3 の numpy と Pillow が要る）
#   - 手元のマークダウン全部を、検査付きで読む
#   sh tools/test/mdv/run.sh [KERNEL|hw|linux|update]    既定は Linux と、QEMU の標準のカーネル（先に make sdimage）
D=$(cd "$(dirname "$0")" && pwd); R=$(cd "$D/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
bad=0
check() { if diff "$D/sample.expect" "$1" > "$T/diff"; then echo "ok: mdv の文字（$2）"; else echo "NG: mdv の文字（$2）"; head -20 "$T/diff"; bad=1; fi; }
case "$1" in
hw)
    N="python3 $R/tools/uart/nos.py"
    $N push "$D/sample.md" /tmp/mdvsample.md > /dev/null
    $N cmd ' mdv -w 60 /tmp/mdvsample.md > /tmp/mdv.out; cat /tmp/mdvsample.md | mdv -w 60 | cmp - /tmp/mdv.out; cat /tmp/mdv.out; rm /tmp/mdvsample.md /tmp/mdv.out' > "$T/out"
    check "$T/out" 実機
    exit $bad ;;
esac
(cd "$T" && gcc -O1 -g -w -c "$R"/third_party/md4c/src/md4c.c "$R"/third_party/md4c/src/entity.c -I"$R/third_party/stb_image" "$R/lib/stb_image/stb_image.c") || exit 1
gcc -std=gnu2x -D_GNU_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -I"$R/third_party/md4c/src" -I"$R/third_party/stb_image" \
    -o "$T/mdv" "$R"/bin/mdv/*.c "$T"/*.o -lm || exit 1
"$T/mdv" -w 60 "$D/sample.md" > "$T/linux"
[ "$1" = update ] && cp "$T/linux" "$D/sample.expect"
check "$T/linux" Linux
python3 "$D/view_test.py" "$T/mdv" 40 & V=$!
n=0
for f in "$R"/*.md "$R"/docs/*.md "$R"/docs/*/*.md "$R"/docs/en/*/*.md; do
    n=$((n+1)); "$T/mdv" "$f" > /dev/null 2> "$T/err" || { echo "NG: $f"; head -5 "$T/err"; bad=1; }
done
echo "ok: マークダウン $n 個を読んだ"
wait $V || bad=1
command -v x86_64-w64-mingw32-gcc > /dev/null && { make -s -C "$R" mdv-pack > "$T/pack" 2>&1 && echo "ok: Windows 用も作れる" || { echo "NG: Windows 用"; tail -5 "$T/pack"; bad=1; }; }
[ "$1" = linux ] || [ "$1" = update ] && exit $bad
K=${1:-$R/build/kslim/kernel8.img}
cp "$R/build/sdcard.img" "$T/sd.img"
mmd -i "$T/sd.img@@1048576" ::/root/test
mcopy -o -i "$T/sd.img@@1048576" "$R"/bin/mdv/* ::/usr/bin/mdv/
# qdrive.py は「> 」をプロンプトとみなすので、リダイレクトのある行はスクリプトに入れる
printf 'cd /root/test\nmdv -w 60 sample.md > a.txt\ncat sample.md | mdv -w 60 > b.txt\nsync\n' > "$T/t.sh"
mcopy -i "$T/sd.img@@1048576" "$D/sample.md" "$T/t.sh" ::/root/test/
python3 "$R/tools/test/qdrive.py" "$K" "$T/sd.img" 200 -- 'sh /root/test/t.sh' > "$T/log" 2>&1
mcopy -n -i "$T/sd.img@@1048576" ::/root/test/a.txt ::/root/test/b.txt "$T/" 2>/dev/null
check "$T/a.txt" Monocs
cmp "$T/a.txt" "$T/b.txt" || { tail -5 "$T/log"; bad=1; }
exit $bad
