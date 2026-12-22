#!/bin/sh
# libtls と同じ形の関数（lib/tls/libtls.c）を Linux で試す（2026-12-13）。BearSSL と lib/tls を gcc（検査付き）で
# コンパイルして tools/tls/libtls_test.c をつなぎ、次を確かめる:
#   1. Gemini のサーバー（証明書を確かめない）: 答えと、証明書のハッシュが openssl の SHA-256 の指紋と同じ
#   2. HTTPS（認証局で確かめる）: 答え。名前の違い・期限切れ・自己署名は断る
#   3. クライアント証明書（RSA と EC）: 手元の openssl s_server（-verify）が受け取った証明書の名前
#   4. 待つ形の fd でも
# 使い方: sh tools/tls/libtls_test.sh（インターネットにつながること）
set -u
export ASAN_OPTIONS=detect_leaks=0
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d)
trap 'kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
SRV=
B=$R/third_party/bearssl
CF="-std=gnu2x -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
mkdir -p "$T/o"
(cd "$B" && ls src/*/*.c) | xargs -P 4 -I{} sh -c 'gcc '"$CF"' -w -I"'"$B"'/inc" -I"'"$B"'/src" -c -o "'"$T"'/o/$(echo {} | tr / _).o" "'"$B"'/{}"'
ar rcs "$T/bearssl.a" "$T"/o/*.o
gcc $CF -Wall -Wno-unused-parameter -I"$R/os/api/include" -I"$B" -c -o "$T/tls.o" "$R/lib/tls/tls.c" 2>&1 | grep -v 'monocs.h' | head
gcc $CF -Wall -Wextra -Wno-unused-parameter -I"$B" -c -o "$T/libtls.o" "$R/lib/tls/libtls.c" || exit 1
gcc $CF -Wall -I"$R/lib/tls" -c -o "$T/test.o" "$R/tools/tls/libtls_test.c" || exit 1
gcc $CF -c -o "$T/shim.o" "$R/tools/tls/linux_shim.c" || exit 1
gcc $CF -o "$T/lt" "$T/test.o" "$T/libtls.o" "$T/tls.o" "$T/shim.o" "$T/bearssl.a" || exit 1
fail=0
ok() { echo "ok: $1"; }
ng() { echo "NG: $1"; fail=1; }

# 1. Gemini
G=geminiprotocol.net
"$T/lt" -k $G 1965 "gemini://$G/" > "$T/g.txt" 2>&1
want=$(echo | openssl s_client -connect $G:1965 -servername $G 2>/dev/null | openssl x509 -outform DER | sha256sum | cut -c1-64)
grep -q '^reply: 20 text/gemini' "$T/g.txt" && ok "gemini reply" || { ng "gemini reply"; cat "$T/g.txt"; }
grep -q "^cert: SHA256:$want\$" "$T/g.txt" && ok "gemini cert hash" || { ng "gemini cert hash (want $want)"; cat "$T/g.txt"; }
"$T/lt" -k -n $G 1965 "gemini://$G/" | grep -q '^reply: 20' && ok "gemini, blocking fd" || ng "gemini, blocking fd"

# 2. HTTPS（確かめる）
GET() { printf '%s' 'GET / HTTP/1.0\r\nHost: '"$1"'\r\n'; }
"$T/lt" example.com 443 "$(GET example.com)" > "$T/h.txt" 2>&1
grep -q '^reply: HTTP/1.[01] 200' "$T/h.txt" && ok "https verified" || { ng "https verified"; cat "$T/h.txt"; }
# 証明書の誤り: 手元の試験用のサーバー（tools/test/curl/tlssrv.py。2026-12-22 までは badssl.com）
python3 "$R/tools/test/curl/tlssrv.py" "$T/tls" 127.0.0.1 18443 > "$T/tlssrv.txt" 2>&1 &
SRV=$!
for i in $(seq 50); do grep -q ready "$T/tlssrv.txt" && break; sleep 0.2; done
L() { n=$1; p=$2; shift 2; "$T/lt" "$@" -C "$T/tls/ca.pem" -s "$n.test" 127.0.0.1 "$p" "$(GET "$n.test")"; }
L good 18443 > "$T/b.txt" 2>&1; grep -q "^reply: HTTP/1.[01] 200" "$T/b.txt" && ok "local good" || { ng "local good"; cat "$T/b.txt"; }
for x in expired:18444 wronghost:18445 selfsigned:18446 untrusted:18447 notyet:18448; do
    if L "${x%:*}" "${x#*:}" > "$T/b.txt" 2>&1; then ng "${x%:*} accepted"; cat "$T/b.txt"
    else ok "${x%:*} refused ($(grep -o 'handshake: .*' "$T/b.txt"))"; fi
done
L selfsigned 18446 -k | grep -q '^reply: HTTP' && ok "self-signed with -k" || ng "self-signed with -k"
kill $SRV; wait $SRV 2>/dev/null; SRV=

# 3. クライアント証明書
cd "$T"
openssl req -x509 -newkey rsa:2048 -nodes -keyout srv.key -out srv.crt -days 2 -subj /CN=localhost 2>/dev/null
openssl req -x509 -newkey rsa:2048 -nodes -keyout rsa.key -out rsa.crt -days 2 -subj /CN=rsa-client 2>/dev/null
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:secp384r1 -nodes -keyout ec.key -out ec.crt -days 2 -subj /CN=ec-client 2>/dev/null
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout ec256.key -out ec256.crt -days 2 -subj /CN=ec256-client 2>/dev/null
for k in rsa ec ec256; do
    openssl s_server -accept 19650 -cert srv.crt -key srv.key -Verify 1 -tls1_2 -rev \
        > "srv_$k.txt" 2>&1 < /dev/null &
    SRV=$!
    sleep 0.6
    PORT=19650
    "$T/lt" -k -c $k.crt -K $k.key 127.0.0.1 $PORT "hello" > "c_$k.txt" 2>&1
    kill $SRV 2>/dev/null; wait $SRV 2>/dev/null; SRV=
    if grep -q "CN *= *$k-client" "srv_$k.txt" && ! grep -q "CONNECTION FAILURE" "srv_$k.txt" && grep -q '^reply: olleh' "c_$k.txt"; then ok "client cert $k"
    else ng "client cert $k"; cat "c_$k.txt" "srv_$k.txt" | head -20; fi
done
exit $fail
