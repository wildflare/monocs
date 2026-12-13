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
for bad in wrong.host expired self-signed untrusted-root; do
    if "$T/lt" $bad.badssl.com 443 "$(GET $bad.badssl.com)" > "$T/b.txt" 2>&1; then ng "badssl $bad accepted"; cat "$T/b.txt"
    else ok "badssl $bad refused ($(grep -o 'handshake: .*' "$T/b.txt"))"; fi
done
"$T/lt" -k self-signed.badssl.com 443 "$(GET self-signed.badssl.com)" | grep -q '^reply: HTTP' && ok "self-signed with -k" || ng "self-signed with -k"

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
