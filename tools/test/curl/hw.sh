# tools/test/curl/run.sh hw が実機で流す（/tmp/curltest で。ネットワークの外へ出る）
curl -s -o /dev/null -w "%{http_code} %{content_type}\n" https://example.com/
curl -s -o /dev/null --tlsv1.3 -w "tls13 %{http_code}\n" https://example.com/
curl -s -o /dev/null --tls-max 1.2 -w "tls12 %{http_code}\n" https://example.com/
# HTTP/2（nghttp2）: 何も付けなくても h2 になる、--http1.1 で 1.1、1 つの接続で 8 本同時、大きめのファイルが 1.1 と同じ中身
curl -s -o /dev/null -w "h2 %{http_version} %{http_code}\n" https://example.com/
curl -s -o /dev/null --http1.1 -w "h1 %{http_version} %{http_code}\n" https://example.com/
curl -s -Z "https://www.cloudflare.com/robots.txt?[1-8]" -o "h2p#1.txt" -w "%{http_version} %{http_code}\n" | sort | uniq -c | tr -s " "
B=https://raw.githubusercontent.com/curl/curl/curl-8_24_0/docs/libcurl/symbols-in-versions
curl -s -o b2.txt -w "big %{http_version} %{http_code}\n" $B
curl -s --http1.1 -o b1.txt $B; cmp b1.txt b2.txt && test -s b2.txt && echo big-same
curl -sL -o /dev/null -w "%{http_code} %{num_redirects} %{url_effective}\n" http://github.com/
# 証明書の正しいもの・誤ったもの: Pi 5 の試験用のサーバー（tlssrv.py。run.sh が $1 にアドレスを渡す）。誤りは 60
t() {
    n=$1; p=$2; shift 2
    curl -s -m 20 --cacert ca.pem --resolve "$n.test:$p:$SRV" --resolve "good.test:8443:$SRV" "$@" "https://$n.test:$p/"
}
SRV=$1
t good 8443; echo "good=$?"
for x in expired:8444 wronghost:8445 selfsigned:8446 untrusted:8447 notyet:8448; do
    t ${x%:*} ${x#*:} > /dev/null; echo "${x%:*}=$?"
done
t good 8449 -o /dev/null -w "tls12-server %{http_code}\n"
t good 8449 -o /dev/null --tlsv1.3; echo "tls13-only=$?"
t good 8450 -L -o /dev/null -w "redirect %{http_code} %{num_redirects}\n"
t selfsigned 8446 -k -o /dev/null -w "insecure %{http_code}\n"
curl -s --compressed -D hdr.txt -o page.html https://www.wikipedia.org/
grep -ci "^content-encoding: gzip" hdr.txt; grep -c "</html>" page.html
run -lcurl easy.c https://example.com/ | sed 's/bytes=[0-9]*/bytes=N/'
run -lmbedtls selftest.c | grep "tests "
# IPv6（家の回線と Wi-Fi のルーターが IPv6 に対応していること。-6 で IPv6 だけ、-4 で IPv4 だけ）
curl -6 -s -o /dev/null -w "%{remote_ip} %{http_code}\n" https://example.com/ | sed 's/^[0-9a-f]*:[0-9a-f:]* /v6 /'
curl -4 -s -o /dev/null -w "%{remote_ip} %{http_code}\n" https://example.com/ | sed 's/^[0-9]*\.[0-9.]* /v4 /'
