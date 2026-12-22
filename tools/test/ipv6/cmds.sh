# tools/test/ipv6/run.sh が QEMU の Monocs で流す（口は lo だけ）
ping -6 -c 2 -i 0.1 localhost | sed 's/time.*//;/^rtt/d'
ping -c 1 ::1 | head -1
ping -c 1 127.0.0.1 | head -1
ping -6 -c 1 127.0.0.1; echo "rc=$?"
ping -c 1 2001:db8::1 | head -2
host localhost
ip -6 addr show lo
ip -br addr show lo
ip -4 addr show lo | grep -c inet6
ip -6 route
ss -Htln6; echo ss6
ss -Htln | grep -c ":22 "
nc -z -v ::1 22; echo "rc=$?"
nc -z -v localhost 22; echo "rc=$?"
curl -s -o /dev/null -w "%{remote_ip} %{http_code}\n" "http://[::1]/etc/services.txt"
echo | nc -q 5 ::1 22 | head -1 | cut -c 1-7
nc -z -v -4 localhost 22; echo "rc=$?"
timeout 1 nc -6 -l 47001; echo "rc=$?"
