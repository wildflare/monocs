#!/bin/sh
# ssh の exec の標準入力を poll・select で待つ試験（実機。NOS_HOST に Wi-Fi のアドレス）
#   sh tools/test/sshexec/run.sh
# 入力が届く前は poll・select が 0（前はいつも読めると答え、`ssh HOST telescope` が止まった）、
# 1 秒後に届いた入力を読み、終わりで EOF になる
set -e
cd "$(dirname "$0")/../../.."
: "${NOS_HOST:?NOS_HOST に実機のアドレスを}"
KEY=${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs}
python3 tools/uart/nos.py push tools/test/sshexec/stdinpoll.c /tmp/sshexec/stdinpoll.c > /dev/null
python3 tools/uart/nos.py --timeout 300 cmd 'cd /tmp/sshexec && make stdinpoll > /dev/null' > /dev/null
OUT=$( (sleep 1; printf 'hello\n') | ssh -o BatchMode=yes -o IdentitiesOnly=yes -i "$KEY" "monocs@$NOS_HOST" '/tmp/sshexec/stdinpoll' 2>&1 | tr -d '\r')
EXP='before: poll=0
before: select=0
read 6 bytes, then EOF'
if [ "$OUT" = "$EXP" ]; then
    echo "ok: ssh exec stdin poll"
else
    echo "FAILED: ssh exec stdin poll"; echo "$OUT"; exit 1
fi
