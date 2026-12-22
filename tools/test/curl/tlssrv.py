#!/usr/bin/env python3
# 試験用の HTTPS サーバー（2026-12-22）。証明書の正しいもの・誤ったものを自分で作り、ポートごとに出す。外のサイト
# （badssl.com。混んでいて時間切れになる）に頼らずに、証明書を断ることを確かめるため。
#   tlssrv.py DIR ADDR [PORT]   DIR に ca.pem（試験の認証局。curl --cacert）を作り、待ち受けたら「ready」を出す
# PORT + 0 good（正しい）、1 expired（期限切れ）、2 wronghost（名前が違う）、3 selfsigned（自己署名）、
#      4 untrusted（知らない認証局）、5 notyet（まだ有効でない）、6 TLS 1.2 だけ、7 good への転送（302）
# good・転送の名前は good.test、ほかは NAME.test
import os, ssl, subprocess, sys, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

d, addr = sys.argv[1], sys.argv[2]
base = int(sys.argv[3]) if len(sys.argv) > 3 else 8443
os.makedirs(d, exist_ok=True)


def ssl_cmd(*a):
    subprocess.run(['openssl', *a], cwd=d, check=True, capture_output=True)


def ca(name):
    ssl_cmd('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes', '-keyout', name + '.key', '-out',
            name + '.pem', '-days', '3650', '-subj', '/CN=Monocs test ' + name, '-addext', 'keyUsage=critical,keyCertSign,cRLSign')


def cert(name, host, issuer, start='20200101000000Z', end='20491231000000Z'):
    with open(f'{d}/{name}.ext', 'w') as f:
        f.write(f'subjectAltName=DNS:{host}\nbasicConstraints=CA:FALSE\n')
    ssl_cmd('req', '-newkey', 'rsa:2048', '-nodes', '-keyout', name + '.key', '-out', name + '.csr', '-subj', '/CN=' + host)
    sign = ['-CA', issuer + '.pem', '-CAkey', issuer + '.key'] if issuer else ['-signkey', name + '.key']
    ssl_cmd('x509', '-req', '-in', name + '.csr', *sign, '-out', name + '.pem', '-extfile', name + '.ext',
            '-not_before', start, '-not_after', end)


class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def do_GET(self):
        redirect = self.server.server_port == base + 7
        body = b'' if redirect else b'hello over tls\n'
        self.send_response(302 if redirect else 200)
        if redirect:
            self.send_header('Location', f'https://good.test:{base}/')
        self.send_header('Content-Type', 'text/plain')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


class S(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, *a):         # 相手が証明書を断って切るのは、試験どおり
        pass


ca('ca')
ca('other')
cert('good', 'good.test', 'ca')
cert('expired', 'expired.test', 'ca', end='20210101000000Z')
cert('wronghost', 'another.test', 'ca')
cert('selfsigned', 'selfsigned.test', None)
cert('untrusted', 'untrusted.test', 'other')
cert('notyet', 'notyet.test', 'ca', start='20480101000000Z')
for i, name in enumerate(('good', 'expired', 'wronghost', 'selfsigned', 'untrusted', 'notyet', 'good', 'good')):
    c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    c.load_cert_chain(f'{d}/{name}.pem', f'{d}/{name}.key')
    if i == 6:
        c.maximum_version = ssl.TLSVersion.TLSv1_2
    s = S((addr, base + i), H)
    s.socket = c.wrap_socket(s.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=s.serve_forever, daemon=True).start()
print('ready', flush=True)
threading.Event().wait()
