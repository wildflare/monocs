#!/bin/sh
# 電源を急に切ったときの試験を、Pi 5 から Wi-Fi で何回か繰り返す（tools/test/power/pwrtest.c）。
#   NOS_HOST=アドレス sh tools/test/power/run.sh soft N   書いている途中に、Monocs が自分でウォッチドッグでリセットする
#                                                       （RAM の中は電源断と同じく消える。SD カードの電源は切れない）
#   NOS_HOST=アドレス sh tools/test/power/run.sh pull N   書いている途中に、人が電源のケーブルを抜いて差し直す
# 毎回、起動したら fsck.fat -n と pwrtest check で調べ、fsync が戻った記録（synced N）が残っているかも見る。
# 書いている間は、Monocs が SD カードに書き出したもの（wbtrace）を Pi 5 で受け、起動したらカードに残った中身と
# セクタごとに比べる（analyze.py。結果は build/power/日時/cycleN）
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
$N_ push "$R/tools/test/power/secdump.c" /root/secdump.c > /dev/null || exit 1
# FAT の領域の終わり（ここより前のセクタは中身まで送る）: MBR の区画 1 の始まりと、FAT32 の BPB から
hexsec() { $N_ cmd " run /root/secdump.c hex $1 1" | awk '$1 ~ /^[0-9]+$/ {print $2}'; }
le() { python3 -c 'import sys; h=bytes.fromhex(sys.argv[1]); o=int(sys.argv[2]); print(int.from_bytes(h[o:o+int(sys.argv[3])], "little"))' "$1" "$2" "$3"; }
mbr=$(hexsec 0)
part=$(le "$mbr" 454 4)
bpb=$(hexsec "$part")
FULL=$(( part + $(le "$bpb" 14 2) + $(le "$bpb" 16 1) * $(le "$bpb" 36 4) ))
ME=$(ip route get "$H" | sed -n 's/.* src \([0-9.]*\).*/\1/p')
PORT=47000
OUT=$R/build/power/$(date +%Y%m%d-%H%M%S)
mkdir -p "$OUT"
echo "partition at $part, FAT area ends at $FULL; trace to $ME:$PORT; results in $OUT"
$N_ cmd ' run /root/pwrtest.c check' > /dev/null 2>&1     # 先にコンパイルしておく（起動の後に書き込みを増やさない）
fail=0
for c in $(seq "$N"); do
    if [ "$MODE" = soft ]; then ms=$(( 1500 + $(od -An -N2 -tu2 /dev/urandom) % 6000 )); WD='watchdog off > /dev/null; '; else ms=-1; WD=; fi
    [ "$MODE" = pull ] && echo "cycle $c: writing; pull the power, then plug it back in" >> "${PULL_LOG:-/dev/stderr}"
    rm -f "$T/trace"
    python3 "$R/tools/test/power/analyze.py" recv $PORT "$T/trace" &
    rp=$!
    ssh $K monocs@$H " wbtrace $ME $PORT $FULL > /dev/null; ${WD:-}run /root/pwrtest.c run $ms" > "$T/out" 2>&1
    synced=$(grep "^synced" "$T/out" | tail -1 | cut -d' ' -f2)
    started=$(grep -c "^started" "$T/out")
    sleep 3
    if ! wait_up; then echo "cycle $c: DID NOT COME BACK"; kill $rp; fail=1; break; fi
    kill $rp; wait $rp 2>/dev/null
    cp "$T/trace" "$OUT/trace.$c" 2>/dev/null
    python3 "$R/tools/test/power/analyze.py" check "$T/trace" "$OUT/cycle$c" > "$T/ana" 2>&1
    $N_ cmd ' fsck.fat -n | grep -v '^note'; run /root/pwrtest.c check; dmesg | grep "previous boot" | tail -1' > "$T/chk" 2>&1
    rec=$(sed -n 's/.*log \([0-9]*\) records.*/\1/p' "$T/chk")
    ok=ok
    # 次のものは、切れたところによっては残ってよい（場所が無駄になるだけ。os/fs/diskio.c の書き出しの順番）:
    # どのファイルにも属さないクラスタ（lost）、ファイルの鎖が大きさより長い、2 つ目の FAT が 1 つ目より遅れている
    # （FatFs は 1 つ目だけを使う）。ほかの問題（フォルダが空きを指す、鎖が大きさより短い…）があれば NG
    python3 - "$T/chk" <<'PY' || ok=NG
import re, sys
bad = 0
for line in open(sys.argv[1]):
    m = re.search(r'has (\d+) clusters but its size needs (\d+)', line)
    if m and int(m.group(1)) > int(m.group(2)):
        continue
    if re.search(r'belong to no file|the FATs differ|files, .* folders|problems? found|^check:|previous boot|^note', line):
        continue
    if line.strip():
        bad = 1
sys.exit(bad)
PY
    grep -q "^check: ok" "$T/chk" || ok=NG
    [ "$started" = 1 ] || ok=NG
    [ -n "$rec" ] && [ "${rec:-0}" -ge "${synced:-0}" ] || ok=NG
    [ $ok = NG ] && fail=1
    echo "cycle $c ($MODE ${ms}ms): $ok  synced ${synced:-0}, kept ${rec:-?}"
    sed 's/^/    /' "$T/chk"
    cat "$T/ana"
done
$N_ cmd ' rm -r /root/pwr /root/pwrtest.c /root/secdump.c' > /dev/null 2>&1
exit $fail
