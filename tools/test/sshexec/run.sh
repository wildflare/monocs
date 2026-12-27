#!/bin/sh
# ssh の exec の試験: 標準入力を poll・select で待つ、-t の行の端末が Linux と同じ（実機。NOS_HOST に実機のアドレス）
#   sh tools/test/sshexec/run.sh
# 入力が届く前は poll・select が 0（前はいつも読めると答え、`ssh HOST telescope` が止まった）、
# 1 秒後に届いた入力を読み、終わりで EOF になる
set -e
cd "$(dirname "$0")/../../.."
: "${NOS_HOST:?NOS_HOST に実機のアドレスを}"
KEY=${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs}
python3 tools/uart/nos.py push tools/test/sshexec/stdinpoll.c /tmp/sshexec/stdinpoll.c > /dev/null
python3 tools/uart/nos.py --timeout 300 cmd 'cd /tmp/sshexec && make stdinpoll > /dev/null && ./stdinpoll < /dev/null > /dev/null' > /dev/null   # 一度動かしておく（初めの 1 回は始まりが遅れ、入力が先に届く）
OUT=$( (sleep 1; printf 'hello\n') | ssh -o BatchMode=yes -o IdentitiesOnly=yes -i "$KEY" "monocs@$NOS_HOST" '/tmp/sshexec/stdinpoll' 2>&1 | tr -d '\r')
EXP='before: poll=0
before: select=0
read 6 bytes, then EOF'
if [ "$OUT" = "$EXP" ]; then
    echo "ok: ssh exec stdin poll"
else
    echo "FAILED: ssh exec stdin poll"; echo "$OUT"; exit 1
fi
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
# 入力を待つ間のシグナル、輪（64KB）の端をまたぐ大きな入力の中身（Linux と同じか）
cc -O1 -Wall -o "$T/stdinsig" tools/test/sshexec/stdinsig.c
head -c 3000000 /dev/urandom > "$T/in"
python3 tools/uart/nos.py push tools/test/sshexec/stdinsig.c /tmp/sshexec/stdinsig.c > /dev/null
python3 tools/uart/nos.py --timeout 300 cmd 'cd /tmp/sshexec && make stdinsig > /dev/null && ./stdinsig < /dev/null > /dev/null' > /dev/null
(sleep 2; cat "$T/in") | "$T/stdinsig" > "$T/want" &
(sleep 2; cat "$T/in") | ssh -o BatchMode=yes -o IdentitiesOnly=yes -i "$KEY" "monocs@$NOS_HOST" /tmp/sshexec/stdinsig > "$T/got"
wait
diff "$T/want" "$T/got" && echo "ok: ssh exec: a signal while waiting, 3MB of input" || exit 1
cc -Wall -o "$T/ttyprobe" tools/test/sshexec/ttyprobe.c
python3 tools/uart/nos.py push tools/test/sshexec/ttyprobe.c /tmp/sshexec/ttyprobe.c > /dev/null
python3 tools/uart/nos.py --timeout 300 cmd 'cd /tmp/sshexec && make ttyprobe > /dev/null' > /dev/null
python3 tools/test/sshexec/ttyrun.py local "$T/ttyprobe" > "$T/want"
python3 tools/test/sshexec/ttyrun.py ssh "$NOS_HOST" /tmp/sshexec/ttyprobe > "$T/got"
diff "$T/want" "$T/got" && echo "ok: ssh -t の行の端末 = Linux（$(wc -l < "$T/want") 行）"
