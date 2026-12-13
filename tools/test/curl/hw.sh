# tools/test/curl/run.sh hw が実機で流す（/tmp/curltest で。ネットワークの外へ出る）
curl -s -o /dev/null -w "%{http_code} %{content_type}\n" https://example.com/
curl -s -o /dev/null --tlsv1.3 -w "tls13 %{http_code}\n" https://example.com/
curl -s -o /dev/null --tls-max 1.2 -w "tls12 %{http_code}\n" https://example.com/
curl -sL -o /dev/null -w "%{http_code} %{num_redirects} %{url_effective}\n" http://github.com/
# badssl.com は、ときどき接続をリセットする（35。Pi 5 の curl でも起きる）。そのときだけ 1 回やり直す
bad() {
    curl -s "https://$1.badssl.com/" > /dev/null; r=$?
    if [ $r = 35 ]; then sleep 1; curl -s "https://$1.badssl.com/" > /dev/null; r=$?; fi
    echo "$1=$r"
}
bad expired
bad wrong.host
bad self-signed
curl -sk -o /dev/null -w "insecure %{http_code}\n" https://self-signed.badssl.com/
curl -s --compressed -D hdr.txt -o page.html https://www.wikipedia.org/
grep -ci "^content-encoding: gzip" hdr.txt; grep -c "</html>" page.html
run -lcurl easy.c https://example.com/ | sed 's/bytes=[0-9]*/bytes=N/'
run -lmbedtls selftest.c | grep "tests "
