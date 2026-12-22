# tools/test/curl/run.sh が QEMU の Monocs で流す（/root/test で）
curl -V | head -1
curl -V | grep -c HTTP2
curl -sI http://127.0.0.1/etc/ | head -1 | tr -d '\r'
curl -s -o got.txt http://127.0.0.1/etc/services.txt && cmp got.txt /etc/services.txt && echo get-same
curl -s -o /dev/null -w "%{http_code} %{size_download} %{num_redirects}\n" http://127.0.0.1/nonexist
curl -sf http://127.0.0.1/nonexist; echo "fail=$?"
curl -s --http2 -o h2up.txt -w "upgrade %{http_version}\n" http://127.0.0.1/etc/services.txt; cmp h2up.txt /etc/services.txt && echo upgrade-same
curl -s file:///root/test/got.txt | cmp - /etc/services.txt && echo file-same
curl -s -o /dev/null -T /etc/services.txt http://127.0.0.1/root/test/up.txt && cmp up.txt /etc/services.txt && echo put-same
curl -s -o /dev/null -w "%{http_code}\n" -X DELETE http://127.0.0.1/root/test/up.txt; ls up.txt 2>/dev/null || echo deleted
curl -s https://127.0.0.1/; echo "tls=$?"
curl -s http://nosuch.invalid/; echo "dns=$?"
curl -s --max-time 1 http://127.0.0.1:9/; echo "connect=$?"
run -lcurl easy.c http://127.0.0.1/etc/services.txt | sed 's/bytes=[0-9]*/bytes=N/'
run -lmbedtls selftest.c | grep "tests "
run -lz example.c > ex.txt 2>&1; echo "zlib-example=$?"
run -lz minigzip.c < /etc/services.txt > s.gz && gunzip -c s.gz | cmp - /etc/services.txt && echo zlib-gzip-same
gzip_src=/usr/share/samples/primes.c
run -lz minigzip.c < $gzip_src > p.gz && run -lz minigzip.c -d < p.gz | cmp - $gzip_src && echo zlib-roundtrip-same
curl -s -o /dev/null -w "%{remote_ip} %{http_code}\n" http://localhost/etc/services.txt
curl -s "http://[::1]:9/"; echo "connect6=$?"
