#!/bin/sh
# IPv4 のないネットワークと同じ状態（wifi ipv4 off）で、DNS・curl・時刻合わせが IPv6 だけで動くか（実機。2026-12-22）
#   sh tools/test/ipv6/only6.sh        USB（192.168.7.2）から操作する。家の回線とルーターが IPv6 に対応していること
# Wi-Fi の IPv4 でつないでいる ssh は切れる。終わったら元に戻す
R=$(cd "$(dirname "$0")/../../.." && pwd)
N="env NOS_HOST=192.168.7.2 python3 $R/tools/uart/nos.py"
fail=0
ok() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "NG: $1（$2。期待は $3）"; fail=1; fi; }
trap '$N cmd "wifi ipv4 on" > /dev/null' EXIT
ok "IPv4 と IPv6 の DNS サーバー" "$($N cmd 'wifi status | grep DNS' | grep -c '[0-9]\.[0-9].*, .*:')" 1
$N cmd 'wifi ipv4 off' > /dev/null
ok "IPv4 のアドレスがない" "$($N cmd 'ip -4 -br addr show wlan0 | grep -c /')" 0
ok "DNS サーバーは IPv6 だけ" "$($N cmd 'wifi status | grep DNS' | grep -c '^wifi: DNS [0-9a-f]*:[^.]*$')" 1
ok "host（覚えていない名前）" "$($N cmd 'host www.kernel.org | grep -c "IPv6 address"' | tail -1)" 1
ok "curl https" "$($N cmd 'curl -s -o /dev/null -w "%{http_code}" https://www.google.com/')" 200
$N push "$R/samples/http_get.c" /tmp/http_get.c > /dev/null
ok "monocs_tcp_connect（名前）" "$($N cmd 'run /tmp/http_get.c www.google.com 80 / | head -1' | grep -c '^HTTP/1.*200')" 1
# 時刻合わせ: Pi 5 の chrony でなく外のサーバーだけにして、わざとずらした時計が戻るか
$N cmd 'svc stop sntp; date -s @1700000000 > /dev/null; svc start /usr/sbin/sntp.c 2.pool.ntp.org' > /dev/null
sleep 10
d=$(( $($N cmd "awk 'BEGIN { srand(); print srand() }'" | tail -1) - $(date +%s) ))
ok "sntp（2.pool.ntp.org）" "$([ $d -ge -2 ] && [ $d -le 2 ] && echo near || echo "$d 秒ずれ")" near
$N cmd 'svc stop sntp; svc start /usr/sbin/sntp.c 192.168.7.1 2.pool.ntp.org -i 3600 -z +0900' > /dev/null
exit $fail
