# services/sshd/ed25519.c を、Python の cryptography（OpenSSL）で作った鍵・署名と比べる（2026-12-18）。
#   python3 tools/ssh/ed25519_test.py [回数]   （tools/ssh/test.sh から。Linux）
# 正しい署名は 1、1 ビット変えた署名・メッセージ・公開鍵、S + L の署名（RFC 8032 の S < L）は 0。RFC 8032 の 7.1 の例も
import os, random, subprocess, sys, tempfile
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives import serialization

R = os.path.dirname(os.path.abspath(__file__)) + '/../..'
B = R + '/third_party/bearssl'
exe = os.path.join(tempfile.mkdtemp(), 'edt')
srcs = [R + '/tools/ssh/ed25519_test.c', R + '/services/sshd/ed25519.c',
        B + '/src/hash/sha2big.c', B + '/src/codec/dec64be.c', B + '/src/codec/enc64be.c']
subprocess.check_call(['gcc', '-std=gnu23', '-O1', '-g', '-fsanitize=address,undefined', '-Wall', '-Wextra',
                       '-I' + B, '-I' + B + '/inc', '-I' + B + '/src', '-o', exe] + srcs)
n = int(sys.argv[1]) if len(sys.argv) > 1 else 300
random.seed(1)
L = 2**252 + 27742317777372353535851937790883648493
cases = []   # (pub, sig, msg, want)
# RFC 8032 の 7.1 の TEST 1・2
cases.append((bytes.fromhex('d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a'),
              bytes.fromhex('e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b'),
              b'', 1))
cases.append((bytes.fromhex('3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c'),
              bytes.fromhex('92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00'),
              bytes([0x72]), 1))
for i in range(n):
    k = Ed25519PrivateKey.generate()
    pub = k.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    msg = os.urandom(random.choice([0, 1, 31, 32, 100, 1000, 5000]))
    sig = k.sign(msg)
    cases.append((pub, sig, msg, 1))
    bit = random.randrange(512)
    bad = bytearray(sig); bad[bit // 8] ^= 1 << (bit % 8)
    cases.append((pub, bytes(bad), msg, 0))
    if msg:
        bm = bytearray(msg); bm[random.randrange(len(msg))] ^= 1 << random.randrange(8)
        cases.append((pub, sig, bytes(bm), 0))
    bp = bytearray(pub); bp[random.randrange(32)] ^= 1 << random.randrange(8)
    cases.append((bytes(bp), sig, msg, 0))
    s = int.from_bytes(sig[32:], 'little') + L      # 同じ点になるが S >= L
    if s < 2**256:
        cases.append((pub, sig[:32] + s.to_bytes(32, 'little'), msg, 0))
inp = ''.join(f"{p.hex()} {s.hex()} {m.hex() or '-'}\n" for p, s, m, _ in cases)
out = subprocess.run([exe], input=inp, capture_output=True, text=True, check=True).stdout.split()
bad = [i for i, (c, o) in enumerate(zip(cases, out)) if str(c[3]) != o]
if len(out) != len(cases) or bad:
    print(f'ed25519: NG ({len(bad)} of {len(cases)} differ, first {bad[:5]})')
    sys.exit(1)
print(f'ed25519: ok ({len(cases)} cases, {sum(c[3] for c in cases)} valid)')
