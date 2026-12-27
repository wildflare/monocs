# services/sshd/chachapoly.c を、RFC 8439 の例と、Python の cryptography（OpenSSL）と比べる（2026-12-27）。
#   python3 tools/ssh/chachapoly_test.py [回数]   （tools/ssh/test.sh から。Linux。GCC の検査付き。CC=cc/slimcc なら slimcc で）
import os, random, struct, subprocess, sys, tempfile
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms
from cryptography.hazmat.primitives.poly1305 import Poly1305

R = os.path.dirname(os.path.abspath(__file__)) + '/../..'
exe = os.path.join(tempfile.mkdtemp(), 'cpt')
cc = os.environ.get('CC')
subprocess.check_call(([cc] if cc else ['gcc', '-std=gnu23', '-O1', '-g', '-fsanitize=address,undefined', '-Wall', '-Wextra']) +
                      ['-o', exe, R + '/tools/ssh/chachapoly_test.c', R + '/services/sshd/chachapoly.c'])
N = int(sys.argv[1]) if len(sys.argv) > 1 else 400
random.seed(1)

def chacha(key, nonce16, data):     # OpenSSL の nonce は 32 ビットのカウンタ + 96 ビット
    return Cipher(algorithms.ChaCha20(key, nonce16), mode=None).encryptor().update(data)
def poly(key, data):
    return Poly1305.generate_tag(key, data)
def seal(key, seq, pkt):
    n = struct.pack('>Q', seq)
    head = chacha(key[32:], struct.pack('<Q', 0) + n, pkt[:4])
    body = chacha(key[:32], struct.pack('<Q', 1) + n, pkt[4:])
    return head + body + poly(chacha(key[:32], struct.pack('<Q', 0) + n, bytes(32)), head + body)

cases = []
def add(op, key, seq, ctr, data, want): cases.append((f'{op} {key.hex()} {seq:x} {ctr:x} {data.hex()}', want))
# RFC 8439 の 2.5.2（Poly1305）と、A.3 の 7〜11（桁上がりの端: r・s・データと答え）
add('p', bytes.fromhex('85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b'), 0, 0, b'Cryptographic Forum Research Group', 'a8061dc1305136c6c22b8baf0c0127a9')
F = 'ff' * 16
for r, s, m, t in [('02', '', F, '03'), ('02', F, '02', '03'), ('01', '', F + 'f0' + 'ff' * 15 + '11', '05'),
                   ('01', '', F + 'fb' + 'fe' * 15 + '01' * 16, '00'), ('02', '', 'fd' + 'ff' * 15, 'fa' + 'ff' * 15)]:
    pad = lambda x: bytes.fromhex(x) + bytes(-len(bytes.fromhex(x)) % 16) + (bytes(16) if not x else b'')
    add('p', pad(r) + pad(s), 0, 0, pad(m), pad(t).hex())
# RFC 8439 の A.1 の 1（鍵・nonce・カウンタが 0 の並びの頭）
add('x', bytes(64), 0, 0, bytes(64), '76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7da41597c5157488d7724e03fb8d84a376a43b8f41518a11cc387b669b2ee6586')
for i in range(N):
    key = os.urandom(64)
    seq = random.choice([0, 1, 255, 65536, 2**32 - 1, random.getrandbits(32)])
    n = random.choice([0, 1, 15, 16, 17, 63, 64, 65, 127, 128, 200, 1000, 8200, random.randrange(3000)])
    data = random.choice([os.urandom(n), bytes(n), b'\xff' * n])
    ctr = random.choice([0, 1, 7, 2**32 - 1, 2**32, 2**40])
    # OpenSSL は 32 ビットのカウンタの繰り上がりを nonce に足さない版もあるので、ブロックごとに求める
    ks = b''.join(chacha(key[:32], struct.pack('<Q', ctr + b) + struct.pack('>Q', seq), bytes(64)) for b in range((n + 63) // 64))
    add('x', key, seq, ctr, data, bytes(a ^ b for a, b in zip(data, ks)).hex())
    pk = random.choice([key[:32], b'\xff' * 32, bytes([255] * 16) + key[:16]])
    add('p', pk, 0, 0, data, poly(pk, data).hex())
    pkt = struct.pack('>I', n + 8) + os.urandom(n + 8)
    out = seal(key, seq, pkt)
    add('s', key, seq, 0, pkt, out.hex())
    add('o', key, seq, 0, out, f'1 {n + 8} ' + (out[:4] + pkt[4:]).hex())
    bad = bytearray(out)
    bad[random.randrange(len(bad))] ^= 1 << random.randrange(8)
    cases.append((f'o {key.hex()} {seq:x} 0 {bytes(bad).hex()}', None))         # 1 ビット違えば断り、中身は復号しない
    cases.append((f'o {key.hex()} {seq ^ 1:x} 0 {out.hex()}', None))              # 通し番号が違えば断る
got = subprocess.run([exe], input='\n'.join(c for c, _ in cases) + '\n', capture_output=True, text=True)
lines = got.stdout.split('\n')
bad = 0
for (c, want), g in zip(cases, lines):
    if want is None:
        ok = g.startswith('0 ') and g.split(' ')[2] == c.split(' ')[4][:-32]
    else:
        ok = g == want
    if not ok:
        bad += 1
        if bad < 4: print('FAIL', c[:100], '\n  got ', g[:120], '\n  want', (want or 'refused')[:120])
if got.returncode or got.stderr or len(lines) != len(cases) + 1: print(got.stderr[:2000]); bad += 1
print(f'{"ok  " if not bad else "FAIL"} chacha20-poly1305: {len(cases)} cases, {bad} bad')
sys.exit(bad != 0)
