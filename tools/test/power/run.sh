#!/bin/sh
# 電源を急に切ったときの試験を、Pi 5 から Wi-Fi で何回か繰り返す（tools/test/power/pwrtest.c）。
#   NOS_HOST=アドレス sh tools/test/power/run.sh soft N   書いている途中に、Monocs が自分でウォッチドッグでリセットする
#                                                       （RAM の中は電源断と同じく消える。SD カードの電源は切れない）
#   NOS_HOST=アドレス sh tools/test/power/run.sh pull N   書いている途中に、人が電源のケーブルを抜いて差し直す
# 毎回、起動したら fsck.fat -n と pwrtest check で調べ、fsync が戻った記録（synced N）が残っているかも見る
set -u
R=$(cd "$(dirname "$0")/../../.." && pwd)
H=${NOS_HOST:?set NOS_HOST}
MODE=${1:-soft}
N=${2:-5}
K="-o ConnectTimeout=5 -o ServerAliveInterval=2 -o ServerAliveCountMax=3 -i ${NOS_SSH_KEY:-$HOME/.ssh/id_ecdsa_monocs}"
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
N_="python3 $R/tools/uart/nos.py"
wait_up() {     # ssh が通るまで（最大 180 秒）
    for i in $(seq 90); do ssh $K monocs@$H ' true' 2>/dev/null && return 0; sleep 2; done
    return 1
}
$N_ push "$R/tools/test/power/pwrtest.c" /root/pwrtest.c > /dev/null || exit 1
$N_ push "$R/bin/fsck.fat.c" /usr/bin/fsck.fat.c > /dev/null || exit 1
fail=0
for c in $(seq "$N"); do
    if [ "$MODE" = soft ]; then ms=$(( 1500 + $(od -An -N2 -tu2 /dev/urandom) % 6000 )); else ms=-1; fi
    [ "$MODE" = pull ] && echo "cycle $c: writing; pull the power, then plug it back in" >> "${PULL_LOG:-/dev/stderr}"
    ssh $K monocs@$H " run /root/pwrtest.c run $ms" > "$T/out" 2>&1
    synced=$(grep "^synced" "$T/out" | tail -1 | cut -d' ' -f2)
    started=$(grep -c "^started" "$T/out")
    sleep 3
    if ! wait_up; then echo "cycle $c: DID NOT COME BACK"; fail=1; break; fi
    $N_ cmd ' fsck.fat -n | grep -v '^note'; run /root/pwrtest.c check; dmesg | grep "previous boot" | tail -1' > "$T/chk" 2>&1
    rec=$(sed -n 's/.*log \([0-9]*\) records.*/\1/p' "$T/chk")
    ok=ok
    grep -q "no problems found" "$T/chk" || ok=NG
    grep -q "^check: ok" "$T/chk" || ok=NG
    [ "$started" = 1 ] || ok=NG
    [ -n "$rec" ] && [ "${rec:-0}" -ge "${synced:-0}" ] || ok=NG
    [ $ok = NG ] && fail=1
    echo "cycle $c ($MODE ${ms}ms): $ok  synced ${synced:-0}, kept ${rec:-?}"
    sed 's/^/    /' "$T/chk"
done
$N_ cmd ' rm -r /root/pwr /root/pwrtest.c' > /dev/null 2>&1
exit $fail
