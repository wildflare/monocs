#!/bin/sh
# BASIC（bin/basic）の試験: 文・関数・RENUM・SAVE（lang.in）、ファイル・INPUT・エラー（errors.in）の出力を *.expect と比べる
#   sh tools/test/basic/run.sh          Linux の gcc（検査付き）で作って
#   sh tools/test/basic/run.sh hw       実機で（NOS_HOST）
#   sh tools/test/basic/run.sh update   *.expect を Linux の結果で作り直す（中身を見て確かめること）
D=$(cd "$(dirname "$0")" && pwd); R=$D/../../..; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; bad=0
export TZ=JST-9 LANG=C.UTF-8
if [ "$1" != hw ]; then
    gcc -std=gnu2x -Wall -Wextra -Wno-clobbered -Werror -g -fsanitize=address,undefined -o "$T/basic" "$R"/bin/basic/*.c -lm || exit 1
fi
for t in lang errors; do
    if [ "$1" = hw ]; then
        python3 "$R/tools/uart/nos.py" push "$D/$t.in" /tmp/basic.in > /dev/null
        python3 "$R/tools/uart/nos.py" cmd ' cd /tmp; basic < basic.in > basic.out 2>&1; cat basic.out' > "$T/out"
    else
        (cd "$T" && ./basic < "$D/$t.in" > out 2>&1)
    fi
    [ "$1" = update ] && cp "$T/out" "$D/$t.expect"
    if diff "$D/$t.expect" "$T/out"; then echo "ok: basic $t"; else echo "NG: basic $t"; bad=1; fi
done
[ "$1" = hw ] || python3 "$D/gfx_test.py" "$T/basic" 60 || bad=1      # 絵（要る: python3 の numpy）
exit $bad
