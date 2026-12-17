# mDNS で問い合わせ、答えた相手と、答えに入っている言葉を出す（tools/test/mdns/run.sh。2026-12-18）
#   python3 query.py 口のアドレス 名前 種類（1 = A、12 = PTR）答えを待つ相手のアドレス 探す言葉...
# 5353 番で聞いてマルチキャストの答えを読む（avahi と同じ形）
import socket, struct, sys, time
iface, name, qtype, peer = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
words = [w.encode() for w in sys.argv[5:]]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
try: s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
except Exception: pass
s.bind(('', 5353))
s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton('224.0.0.251') + socket.inet_aton(iface))
s.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(iface))
s.settimeout(0.3)
qn = b''.join(bytes([len(p)]) + p.encode() for p in name.split('.')) + b'\0'
s.sendto(struct.pack('>6H', 0, 0, 1, 0, 0, 0) + qn + struct.pack('>2H', qtype, 1), ('224.0.0.251', 5353))
end = time.time() + 3
while time.time() < end:
    try: d, a = s.recvfrom(1500)
    except socket.timeout: continue
    if a[0] == peer and struct.unpack('>H', d[2:4])[0] & 0x8000:
        found = [w.decode() for w in words if w in d]
        if len(found) == len(words):
            print('ok')
            sys.exit(0)
print('no answer')
sys.exit(1)
