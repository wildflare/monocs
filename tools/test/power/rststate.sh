#!/bin/sh
# SD カードをいろいろな状態にしてリセットし、起動するかを数える（rststate.c）。Monocs の実機、USB でつないで。
#   NOS_HOST=192.168.7.2 sh tools/test/power/rststate.sh 回数 状態 [状態…]     状態は idle・rcv・prg・data・long・reboot、"rcv quiet" など
#   VBUS=1 を付けると、起動しなかったとき Pi 5 の USB の電源を切って入れ直す（sudo）。なければ、そこで止まる
# 起動しないとき、Pi 5 には 0a5c:2764（SoC の ROM が USB からの起動を待っている）と見える
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd); H=${NOS_HOST:?set NOS_HOST}; N=$1; shift
K="-i ${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs} -o BatchMode=yes -o ConnectTimeout=3 -o LogLevel=ERROR -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null"
up() {      # 起動するまで（$1 秒まで）
    e=$(($(date +%s) + $1))
    while [ "$(date +%s)" -lt $e ]; do ssh $K monocs@$H ' true' 2>/dev/null && return 0; sleep 1; done
    return 1
}
vbus() {    # Pi 5 の USB の口の電源を全部切って、5 秒後に入れる（4 つの口は 1 つの電源）
    for v in 1 0; do
        for p in /sys/bus/usb/devices/*-0:1.0/usb*-port*/disable; do echo $v | sudo tee $p > /dev/null; done
        [ $v = 1 ] && sleep 5
    done
}
python3 "$R/tools/uart/nos.py" push "$R/tools/test/power/rststate.c" /root/rststate.c > /dev/null || exit 1
for s in "$@"; do
    ok=0; ng=0
    for i in $(seq "$N"); do
        t=$(date +%s)
        # /tmp は起動のたびに空になる: 印が残っていれば、リセットされていない
        timeout 40 ssh $K -o ServerAliveInterval=1 -o ServerAliveCountMax=3 monocs@$H " touch /tmp/rst.mark; sync; run /root/rststate.c $s" 2>&1 | grep -E "could not|no free|usage|still busy 1"
        sleep 3
        if up 60; then
            if ssh $K monocs@$H ' test -e /tmp/rst.mark' 2>/dev/null; then echo "$s: $i 回目はリセットされていない"; exit 1; fi
            ok=$((ok + 1))
            ssh $K monocs@$H ' cat /var/log/dmesg.crash' 2>/dev/null | grep -a 'rststate: ' | tail -1
        else
            ng=$((ng + 1))
            echo "$s: $i 回目に起動しない（$(lsusb | grep -o '0a5c:.*' || echo 'USB に見えない')）"
            [ "${VBUS:-0}" = 1 ] || exit 1
            vbus; up 60 || { echo "USB の電源を入れ直しても戻らない"; exit 1; }
        fi
    done
    echo "$s: 起動した $ok、しなかった $ng（最後の 1 回 $(($(date +%s) - t)) 秒）"
done
python3 "$R/tools/uart/nos.py" cmd ' fsck.fat -n | tail -n 3; rm /root/rststate.c'
