#!/bin/sh
# 起動した直後に fd を操作して、固まり（ウォッチドッグのリセット）を再現させる試験（2026-12-23）
#   sh tools/test/soak/fdboot.sh [回数 [分 [Wi-Fi のアドレス]]]
# 1 回ごとに再起動し、つながったらすぐに fdsoak.py を流す。Wi-Fi のアドレスがあれば USB と交互に。固まったら 1 で終わる
cd "$(dirname "$0")/../../.." || exit 2
i=0
while [ $i -lt "${1:-6}" ]; do
    i=$((i + 1)); H=192.168.7.2
    [ -n "$3" ] && [ $((i % 2)) = 0 ] && H=$3
    NOS_HOST=192.168.7.2 python3 tools/uart/nos.py reboot > /dev/null || { echo "round $i: reboot failed"; exit 1; }
    k=0; until ping -c 1 -W 1 $H > /dev/null 2>&1; do k=$((k + 1)); [ $k -gt 60 ] && { echo "round $i: $H に届かない"; exit 1; }; sleep 1; done
    echo "== round $i ($H) $(date +%T)"
    NOS_HOST=$H python3 tools/test/soak/fdsoak.py "${2:-1}" $((1000 + i)) || exit 1
done
