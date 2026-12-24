#!/bin/sh
# libpcap・tcpdump（/usr/lib/pcap・/usr/bin/tcpdump）を QEMU の Monocs で試す（2026-12-24）
#   sh tools/test/tcpdump/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
# 1. tcpdump の公式の試験（third_party/tcpdump/tests の TESTLIST、606 通り）: 同じソースを Pi 5 の gcc で作った tcpdump と、
#    -r で読んだ出力と終了の値が同じ。QEMU 3 つに分けて同時に流す（1〜2 分）
# 2. traffic.c（-lpcap）: lo の口を開いて、フィルターで数える・ファイルに書く
# 3. tcpdump -i lo: サービス ticker.c が 0.1 秒ごとに送る UDP を -c 5 で受ける、-w と -r、Ctrl-C で数を出して終わる
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
D=$R/tools/test/tcpdump
T=$(mktemp -d "$R/build/tcpdump-test.XXXXXX")
trap 'rm -rf "$T"' EXIT
fail=0
ng() { echo "NG: $1"; fail=1; }

# Linux で作った同じ版（build/tcpdump-linux に覚える）
L=$R/build/tcpdump-linux
KEY=$(git -C "$R/third_party/tcpdump" rev-parse HEAD)$(git -C "$R/third_party/libpcap" rev-parse HEAD)
if [ "$(cat "$L/stamp" 2>/dev/null)" != "$KEY" ]; then
    rm -rf "$L"
    for m in libpcap tcpdump; do
        mkdir -p "$L/$m"
        (cd "$R/third_party/$m" && git archive --format=tar HEAD) | tar xf - -C "$L/$m"
        (cd "$L/$m" && sh ./autogen.sh) > "$L/$m.log" 2>&1
    done
    (cd "$L/libpcap" && ./configure --with-pcap=null --disable-shared --disable-usb --disable-dbus --disable-rdma --without-libnl &&
        make -j4 libpcap.a) >> "$L/libpcap.log" 2>&1 || { echo "$0: Linux の libpcap を作れない（$L/libpcap.log）"; exit 1; }
    (cd "$L/tcpdump" && ./configure --without-crypto --without-cap-ng --without-smi && make -j4 tcpdump) >> "$L/tcpdump.log" 2>&1 ||
        { echo "$0: Linux の tcpdump を作れない（$L/tcpdump.log）"; exit 1; }
    echo "$KEY" > "$L/stamp"
fi

# 公式の試験を、シェルのスクリプト 3 つに
mkdir "$T/pcaps"
cp "$R"/third_party/tcpdump/tests/*.pcap "$R"/third_party/tcpdump/tests/*.pcapng "$T/pcaps/" 2>/dev/null || true
python3 - "$R/third_party/tcpdump/tests/TESTLIST" "$T" <<'P'
import sys, shlex
n = 0
f = [open("%s/t%d.sh" % (sys.argv[2], i), "w") for i in range(3)]
for l in open(sys.argv[1]):
    w = l.split()
    if not w or w[0].startswith("#"):
        continue
    opts = [x for x in w[3:] if x != "SPECIAL_t"]
    f[n % 3].write("echo '== %s'\ntcpdump -# -n -t -r pcaps/%s %s 2> /dev/null\necho \"rc $?\"\n" %
                   (w[0] + " " + " ".join(opts).replace("'", ""), w[1], " ".join(opts)))
    n += 1
P
export TZ=UTC0
for i in 0 1 2; do
    (cd "$T" && PATH="$L/tcpdump:$PATH" sh "t$i.sh" > "linux$i.txt")
    cp "$R/build/sdcard.img" "$T/sd$i.img"
    P="$T/sd$i.img@@1048576"
    mmd -i "$P" ::/root/test
    mcopy -s -i "$P" "$T/pcaps" "$T/t$i.sh" "$D/traffic.c" "$D/ticker.c" ::/root/test/
    (python3 "$R/tools/test/qterm.py" "$K" "$T/sd$i.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
        "keys:export TZ=UTC0; sh t$i.sh > out.txt; echo done\"\"-1\r" 'until:done-1:500' > "$T/q$i.log" 2>&1) &
done
wait
total=0
for i in 0 1 2; do
    mcopy -n -i "$T/sd$i.img@@1048576" ::/root/test/out.txt "$T/monocs$i.txt" 2>/dev/null || { ng "out.txt がない（$i）"; continue; }
    total=$((total + $(grep -c '^== ' "$T/monocs$i.txt")))
    diff "$T/linux$i.txt" "$T/monocs$i.txt" > "$T/d" || { ng "公式の試験 $i（< Linux, > Monocs）"; head -30 "$T/d"; }
done
[ "$total" = "$(grep -vc '^#\|^$' "$R/third_party/tcpdump/tests/TESTLIST")" ] || ng "試験の数が $total"
[ $fail = 0 ] && echo "ok: 公式の試験 $total 通りが Linux と同じ"

# 口から取る
P="$T/sd0.img@@1048576"
python3 "$R/tools/test/qterm.py" "$K" "$T/sd0.img" 40 160 'until:/> :120' 'keys:cd /root/test\r' 'until:/root/test> :30' \
    'keys:tcpdump -D > dev.txt; run -lpcap traffic.c > traffic.txt; svc start ticker.c; tcpdump -nn -t -i lo -c 5 udp port 6001 > live.txt 2> live2.txt; tcpdump -i lo -c 4 -w w.pcap udp port 6001 2> /dev/null; tcpdump -nn -t -r w.pcap > w.txt 2> /dev/null; tcpdump -i nosuch 2> err.txt; echo "rc $?" >> err.txt; echo done""-1\r' \
    'until:done-1:300' 'keys:tcpdump -nn -t -i any udp port 6001 > c.txt 2> c2.txt; echo "rc $?" >> c2.txt; echo done""-2\r' \
    wait:3 'keys:\x03' 'until:done-2:20' > "$T/q.log" 2>&1 || true
for f in dev traffic live live2 w err c c2; do mcopy -n -i "$P" ::/root/test/$f.txt "$T/$f.txt" 2>/dev/null || : > "$T/$f.txt"; done
grep -q '^[0-9]*\.lo \[Up, Running, Loopback\]' "$T/dev.txt" || ng "tcpdump -D"
printf 'device any loopback 0 up 1\ndevice lo loopback 1 up 1\nno device 1\nudp 3\nsyn 2\nall 1\n' | diff - "$T/traffic.txt" || ng "traffic.c"
[ "$(grep -c '^IP 127.0.0.1.[0-9]* > 127.0.0.1.6001: UDP, length 10$' "$T/live.txt")" = 5 ] && grep -q '^5 packets captured' "$T/live2.txt" || { ng "-c 5"; cat "$T/live.txt" "$T/live2.txt"; }
[ "$(grep -c '6001: UDP, length 10$' "$T/w.txt")" = 4 ] || ng "-w と -r"
grep -q 'nosuch: No such device exists' "$T/err.txt" && grep -q '^rc 1' "$T/err.txt" || { ng "ない口"; cat "$T/err.txt"; }
[ "$(grep -c '6001: UDP' "$T/c.txt")" -ge 5 ] && grep -q 'packets captured' "$T/c2.txt" && grep -q '^rc 0' "$T/c2.txt" || { ng "Ctrl-C"; tail -3 "$T/c.txt"; cat "$T/c2.txt"; }
[ $fail = 0 ] && echo "ok: 口から取る（-D・-c・-w・-r・ない口・Ctrl-C・-lpcap のプログラム）"
[ -n "${KEEP:-}" ] && { mkdir -p "$KEEP"; cp "$T"/*.txt "$T"/*.log "$KEEP/"; }
exit $fail
