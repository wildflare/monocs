#!/bin/sh
# 本物の curl（third_party/curl。/usr/bin/curl と /usr/lib/curl = -lcurl）の試験（2026-12-13）。
#   sh tools/test/curl/run.sh [KERNEL]  QEMU（既定は標準の slimcc 版。先に make sdimage）。相手は 127.0.0.1 の httpd:
#       -V、HEAD、GET（中身が同じ）、-w、-f の 22、file://、PUT（-T）、つながらない 7、名前が引けない 6、
#       libcurl の easy・URL の関数を使うアプリ（easy.c）
#       mbedTLS の自己試験（third_party/mbedtls/programs/test/selftest.c、30 項目）は QEMU・実機の両方で。
#       QEMU では HTTP/2 の Upgrade を頼んでも 1.1 の httpd から取れること、zlib（-lz）の試験も: zlib の test/example.c、test/minigzip.c で圧縮して Monocs の gunzip で戻す、その逆
#   sh tools/test/curl/run.sh hw        実機（nos.py。NOS_HOST で Wi-Fi）: https（example.com、TLS 1.2・1.3）、
#       HTTP/2（nghttp2。既定で h2、--http1.1、1 つの接続で 8 本同時、1.1 と同じ中身）、
#       -L の転送、証明書の誤り（期限切れ・まだ有効でない・名前の違い・自己署名・知らない認証局）を断る（相手は
#       この Pi 5 で動かす tlssrv.py）、-k、--compressed、easy.c で https
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/curl
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
if [ "${1:-}" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    $N push "$D/easy.c" /tmp/curltest/easy.c > /dev/null
    $N push "$D/hw.sh" /tmp/curltest/hw.sh > /dev/null
    $N push "$R/third_party/mbedtls/programs/test/selftest.c" /tmp/curltest/selftest.c > /dev/null
    # 証明書の試験の相手（tlssrv.py）を、この Pi 5 の、実機へ届くアドレスで待たせる
    SRV=$(ip -4 route get "${NOS_HOST:-192.168.7.2}" | sed -n 's/.* src \([0-9.]*\).*/\1/p')
    python3 "$D/tlssrv.py" "$T/tls" "$SRV" > "$T/srv.txt" 2>&1 &
    SPID=$!
    trap 'kill $SPID 2>/dev/null; rm -rf "$T"' EXIT
    for i in $(seq 50); do grep -q ready "$T/srv.txt" && break; sleep 0.2; done
    grep -q ready "$T/srv.txt" || { echo "FAILED: tlssrv.py"; cat "$T/srv.txt"; exit 1; }
    $N push "$T/tls/ca.pem" /tmp/curltest/ca.pem > /dev/null
    $N --timeout 900 cmd "cd /tmp/curltest; sh hw.sh $SRV" > "$T/out.txt" 2>&1 || true
    tr -d '\r' < "$T/out.txt" > "$T/o2"
    if diff "$D/hw.expect" "$T/o2" > "$T/d"; then
        echo "ok: curl hw ($(wc -l < "$D/hw.expect") 行)"
    else
        echo "DIFF: curl hw (< 期待, > 実機)"; cat "$T/d"; exit 1
    fi
    exit 0
fi
K=${1:-$R/build/kslim/kernel8.img}
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$D/easy.c" "$D/qemu.sh" "$R/third_party/mbedtls/programs/test/selftest.c" \
    "$R/third_party/zlib/test/example.c" "$R/third_party/zlib/test/minigzip.c" ::/root/test/
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 100 120 'until:/> :120' \
    'keys:cd /root/test; sh qemu.sh > out.txt 2>&1; echo shell""-ok\r' \
    'until:shell-ok:1800' screen > "$T/qemu.log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt "$T/out.txt" 2>/dev/null || echo "(out.txt がない)"
if diff "$D/qemu.expect" "$T/out.txt" > "$T/d"; then
    echo "ok: curl qemu ($(wc -l < "$D/qemu.expect") 行)"
else
    echo "DIFF: curl qemu (< 期待, > Monocs)"; cat "$T/d"; tail -20 "$T/qemu.log"; exit 1
fi
