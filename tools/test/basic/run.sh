#!/bin/sh
# BASIC（bin/basic）の試験: 文・関数・RENUM・SAVE（lang.in）、ファイル・INPUT・エラー（errors.in）、長く動いて C に
# 直るプログラムとの行き来（switch.in）の出力を *.expect と比べる。それぞれ、インタプリタだけ（BASIC_COMPILE=0）、
# 初めから C に直す（1）、ふつう（長くなったら直す）の 3 通り
# リファレンス（docs/manual/basic-reference.md）の例は doc_test.py
#   sh tools/test/basic/run.sh          Linux の gcc（検査付き）で作って。乱数のプログラム（native_test.py）と絵も
#   sh tools/test/basic/run.sh hw       実機で（NOS_HOST）
#   sh tools/test/basic/run.sh update   *.expect を Linux の結果で作り直す（中身を見て確かめること）
D=$(cd "$(dirname "$0")" && pwd); R=$(cd "$D/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export TZ=JST-9 LANG=C.UTF-8
nos() { python3 "$R/tools/uart/nos.py" "$@"; }
[ -x "$R/cc/slimcc" ] && export BASIC_CC="$R/cc/slimcc -std=c23"       # なければ gcc
if [ "$1" != hw ]; then
    gcc -std=gnu2x -Wall -Wextra -Wno-clobbered -Werror -g -fsanitize=address,undefined -o "$T/basic" "$R"/bin/basic/*.c -lm || exit 1
    gcc -std=gnu2x -w -O1 -DPART_SIZE=20 -o "$T/basic20" "$R"/bin/basic/*.c -lm || exit 1      # 部分どうしの行き来を増やす
    # 時間のかかるものは、下の決まった入力の試験と同時に（絵には python3 の numpy が要る）
    export ASAN_OPTIONS=detect_leaks=0
    (python3 "$D/native_test.py" "$T/basic" 60 || touch "$T/bad") > "$T/native" 2>&1 &
    (python3 "$D/native_test.py" "$T/basic20" 25 7000 || touch "$T/bad") > "$T/parts" 2>&1 &
    (python3 "$D/gfx_test.py" "$T/basic" 60 || touch "$T/bad") > "$T/gfx" 2>&1 &
    (python3 "$D/doc_test.py" "$T/basic" || touch "$T/bad") > "$T/doc" 2>&1 &
    (python3 "$D/play_test.py" "$T/basic" || touch "$T/bad") > "$T/play" 2>&1 &
    (python3 "$D/key_test.py" "$T/basic" || touch "$T/bad") > "$T/key" 2>&1 &
    unset ASAN_OPTIONS
fi
check() {   # 名前 BASIC_COMPILE の値
    if diff "$D/$1.expect" "$T/$1$2"; then echo "ok: basic $1 (BASIC_COMPILE=$2)"; else echo "NG: basic $1 (BASIC_COMPILE=$2)"; touch "$T/bad"; fi
}
for t in lang errors switch; do
    [ "$1" = hw ] && nos push "$D/$t.in" /tmp/basic.in > /dev/null
    for m in 0 1 2; do
        if [ "$1" = hw ]; then
            nos cmd " cd /tmp; BASIC_COMPILE=$m basic < basic.in > basic.out 2>&1; cat basic.out" > "$T/$t$m"
        else
            mkdir "$T/$t$m.d"; (cd "$T/$t$m.d" && BASIC_COMPILE=$m "$T/basic" < "$D/$t.in" > "$T/$t$m" 2>&1)
        fi
        [ "$1$m" = update0 ] && cp "$T/${t}0" "$D/$t.expect"
        check $t $m
    done
done
wait
if [ "$1" = hw ]; then      # 端末で（ssh -t）
    printf '#!/bin/sh\nexec ssh -tt -q -i "%s" -o IdentitiesOnly=yes -o BatchMode=yes monocs@%s basic\n' \
        "${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs}" "$NOS_HOST" > "$T/hwbasic"
    chmod +x "$T/hwbasic"
    for t in play key; do python3 "$D/${t}_test.py" "$T/hwbasic" || touch "$T/bad"; done
fi
if [ "$1" != hw ]; then cat "$T/native" "$T/parts" "$T/gfx" "$T/doc" "$T/play" "$T/key"; else python3 "$D/doc_test.py" hw || touch "$T/bad"; fi
[ ! -e "$T/bad" ]
