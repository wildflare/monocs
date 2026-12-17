#!/bin/sh
# mDNS（NAME.local）を実機で確かめる（2026-12-18。compat_dev.sh の 20）。Pi 5 から USB（192.168.7.1）と、
# NOS_HOST があれば Wi-Fi の口で、NAME.local・_ssh._tcp・サービスの一覧を問い合わせ、名前で ssh し、Monocs から
# Pi 5 の NAME.local を引く。Pi 5 の 5353 番を avahi と分け合う（SO_REUSEPORT）
#   sh tools/test/mdns/run.sh
R=$(cd "$(dirname "$0")/../../.." && pwd)
N="python3 $R/tools/uart/nos.py"
Q="python3 $R/tools/test/mdns/query.py"
name=$($N cmd hostname | tr -d '\r')
fail=0
check() {   # 説明 口のアドレス 名前 種類 相手 言葉...
    what=$1; shift
    # Wi-Fi のマルチキャストはときどき落ちるので、3 回まで聞き直す（本物の mDNS のクライアントも聞き直す）
    for try in 1 2 3; do
        sleep 1.2   # lwIP は同じ口で 1 秒の内にマルチキャストを 2 回送らない
        if $Q "$@" > /dev/null; then echo "ok: mdns $what"; return; fi
    done
    echo "NG: mdns $what"; fail=1
}
for pair in "usb 192.168.7.1 192.168.7.2" ${NOS_HOST:+"wifi $(ip -4 -o route get "$NOS_HOST" | sed -n 's/.* src \([0-9.]*\).*/\1/p') $NOS_HOST"}; do
    set -- $pair
    check "$1 $name.local" "$2" "$name.local" 1 "$3" "$name"
    check "$1 _ssh._tcp" "$2" _ssh._tcp.local 12 "$3" "$name" _ssh
    check "$1 services" "$2" _services._dns-sd._udp.local 12 "$3" _ssh _http
done
if [ "$(ssh -i ~/.ssh/id_ecdsa_monocs -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
        -o LogLevel=ERROR -o ConnectTimeout=10 "monocs@$name.local" hostname 2>/dev/null | tr -d '\r')" = "$name" ]; then
    echo "ok: mdns ssh $name.local"
else echo "NG: mdns ssh $name.local"; fail=1; fi
me=$(hostname)
if $N cmd "host $me.local" | grep -q "has address"; then echo "ok: mdns Monocs -> $me.local"
else echo "NG: mdns Monocs -> $me.local"; fail=1; fi
exit $fail
