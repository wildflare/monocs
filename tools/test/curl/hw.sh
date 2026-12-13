# tools/test/curl/run.sh hw が実機で流す（/tmp/curltest で。ネットワークの外へ出る）
curl -s -o /dev/null -w "%{http_code} %{content_type}\n" https://example.com/
curl -s -o /dev/null --tlsv1.3 -w "tls13 %{http_code}\n" https://example.com/
curl -s -o /dev/null --tls-max 1.2 -w "tls12 %{http_code}\n" https://example.com/
curl -sL -o /dev/null -w "%{http_code} %{num_redirects} %{url_effective}\n" http://github.com/
curl -s https://expired.badssl.com/ > /dev/null; echo "expired=$?"
curl -s https://wrong.host.badssl.com/ > /dev/null; echo "wrong-host=$?"
curl -s https://self-signed.badssl.com/ > /dev/null; echo "self-signed=$?"
curl -sk -o /dev/null -w "insecure %{http_code}\n" https://self-signed.badssl.com/
run -lcurl easy.c https://example.com/ | sed 's/bytes=[0-9]*/bytes=N/'
run -lmbedtls selftest.c | grep "tests "
