#!/bin/sh
# 実機の /usr/bin（付いてくるコマンド）と /usr/sbin（サービス）を、リポジトリのソースに入れ替える（どちらもソースの
# まま。名前で打てば、その場でコンパイルして動く）。
#   NOS_HOST=アドレス sh tools/update_bin.sh
# 1. bin・services を /usr/bin.new・/usr/sbin.new に送る（今のものはそのまま）
# 2. sftp で /usr/bin・/usr/sbin と入れ替え、/etc/services.txt を置き換える（シェルを通さない名前の変更）
#    （自分で足したサービスの行 = /usr/sbin の外のものは、終わりに写して残す）
# 3. 古いものを消して、再起動する（サービスを新しいソースで始める）
set -eu
: "${NOS_HOST:?NOS_HOST を設定してください（Wi-Fi のアドレス）}"
N="python3 tools/uart/nos.py"
KEY=${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs}
SFTP="sftp -q -b - -o BatchMode=yes -o IdentitiesOnly=yes -i $KEY monocs@$NOS_HOST"
$N cmd 'rm -rf /usr/bin.new /usr/sbin.new' > /dev/null
$N pushdir bin /usr/bin.new | tail -1
sh tools/awk/mkawk.sh build/awk
$N pushdir build/awk /usr/bin.new/awk | tail -1
sh tools/grep/mkgrep.sh build/grep
$N pushdir build/grep /usr/bin.new/grep | tail -1
sh tools/jq/mkjq.sh build/jq
$N pushdir build/jq /usr/bin.new/jq | tail -1
sh tools/tls/mklib.sh > /dev/null     # curl のコマンド（build/curl-bin。libcurl は /usr/lib/curl）
$N pushdir build/curl-bin /usr/bin.new/curl | tail -1
$N pushdir build/tcpdump-bin /usr/bin.new/tcpdump | tail -1
$N pushdir services /usr/sbin.new | tail -1
$N cmd 'rm -f /usr/sbin.new/services.txt' > /dev/null
LIST=$(mktemp)
trap 'rm -f "$LIST"' EXIT
$N cmd ' cat /etc/services.txt' > "$LIST.now"
{ cat services/services.txt; awk '$1 ~ "^/" && $1 !~ "^/usr/sbin/"' "$LIST.now"; } > "$LIST"
rm -f "$LIST.now"
$SFTP <<SFTP
-rename /usr/bin /usr/bin.old
rename /usr/bin.new /usr/bin
-rename /usr/sbin /usr/sbin.old
rename /usr/sbin.new /usr/sbin
put $LIST /etc/services.txt.tmp
-rm /etc/services.txt
rename /etc/services.txt.tmp /etc/services.txt
SFTP
$N cmd 'rm -rf /usr/bin.old /usr/sbin.old; ls /usr/bin | wc -l; ls /usr/sbin'
echo "update_bin: 入れ替えました。再起動します"
$N reboot | tail -1
