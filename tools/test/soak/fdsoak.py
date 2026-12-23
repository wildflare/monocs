#!/usr/bin/env python3
# 実機で fd（ファイルマネージャー）を長く操作し続け、固まり（ウォッチドッグのリセット）を再現させる試験（2026-12-22）
#   NOS_HOST=アドレス python3 tools/test/soak/fdsoak.py [分 [種]]
# ssh の端末で fd を開き、移動・表示・並べ替え・less と mi で開く・端末の大きさの変更・急な切断を乱数で繰り返す。
# 削除・貼り付け・名前の変更・コマンドのキーは送らない。裏で HTTP の読み出しも流す（ネットワークの割り込みを増やす）。
# 1 回ごとに uptime が戻っていないか（再起動していないか）を見て、戻っていたら最後に送ったキーと dmesg.crash を出して 1 で終わる
import fcntl, os, pty, random, re, select, struct, subprocess, sys, termios, threading, time, urllib.request

HOST = os.environ['NOS_HOST']
KEY = os.environ.get('NOS_SSH_KEY', os.path.expanduser('~/.ssh/id_ecdsa_monocs'))
SSH = ['ssh', '-o', 'BatchMode=yes', '-o', 'IdentitiesOnly=yes', '-o', 'ConnectTimeout=10', '-i', KEY, 'monocs@' + HOST]
minutes = float(sys.argv[1]) if len(sys.argv) > 1 else 10
seed = int(sys.argv[2]) if len(sys.argv) > 2 else int(time.time())
rnd = random.Random(seed)
MOVE = [b'\x1b[A', b'\x1b[B', b'\x1b[B', b'\x1b[5~', b'\x1b[6~', b'\x1b[H', b'\x1b[F', b'j', b'k', b'\x7f', b'\x1b[D']
VIEW = [b'v', b'.', b'n', b's', b't', b'?q']


def remote(cmd, timeout=40):
    try:
        r = subprocess.run(SSH[:1] + ['-o', 'SetEnv=MONOCS_STOP_APP=1'] + SSH[1:] + [cmd], capture_output=True, text=True, timeout=timeout, stdin=subprocess.DEVNULL)
        return r.stdout if r.returncode != 255 else None
    except subprocess.TimeoutExpired:
        return None


def uptime(timeout=40):
    m = re.match(r'(?:(\d+) days?, )?(\d+):(\d+):(\d+)', remote('uptime', timeout) or '')
    return None if not m else int(m[1] or 0) * 86400 + int(m[2]) * 3600 + int(m[3]) * 60 + int(m[4])


class Term:
    def __init__(self):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            os.execvp('ssh', SSH[:1] + ['-tt'] + SSH[1:])
        self.log = []
        self.tail = b''
        self.resize(40, 120)

    def resize(self, rows, cols):
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack('HHHH', rows, cols, 0, 0))

    def read(self, t):                  # t 秒の間に届いたもの
        out, end = b'', time.time() + t
        while (left := end - time.time()) > 0:
            if select.select([self.fd], [], [], left)[0]:
                try:
                    out += os.read(self.fd, 65536)
                except OSError:
                    break
        self.tail = (self.tail + out)[-160:]
        return out

    def until(self, pat, t):
        out, end = b'', time.time() + t
        while time.time() < end and not re.search(pat, out):
            out += self.read(0.05)
        return re.search(pat, out) is not None

    def send(self, b):
        self.log.append((round(time.time(), 2), b))
        os.write(self.fd, b)

    # 答えないときに、何をしているかを調べる: 別の ssh を待たせると、sshd がコンソールのアプリの名前とコア 0 の番地を
    # 知らせる。キーを送って、画面の出力が戻るか
    def probe(self):
        try:
            who = subprocess.run(SSH + ['true'], capture_output=True, text=True, timeout=5,
                                 stdin=subprocess.DEVNULL).stderr
        except subprocess.TimeoutExpired as e:
            who = (e.stderr or b'').decode(errors='replace')
        got = {}
        for k in (b'j', b'\r', b'\x1b', b'q'):
            self.send(k)
            got[k] = len(self.read(1.5))
        return f'{who.strip()} 前の出力 {self.tail!r} 答え {got}'

    def close(self):
        os.close(self.fd)
        try:
            os.kill(self.pid, 9)
        except ProcessLookupError:
            pass
        os.waitpid(self.pid, 0)


def session(t):
    """1 回分。画面が答えなくなったら、その理由の文"""
    if not t.until(rb'> $', 20):
        return 'プロンプトが出ない'
    # fd が終わってもシェルに戻さず、また fd を始める: 戻すと、続くキー（↑ と Enter など）がシェルの履歴の
    # コマンドを動かしてしまう。fd の設定・覚えは専用の HOME に
    t.send(b' while :; do HOME=/tmp/fdsoak fd ' + rnd.choice([b'/usr', b'/usr/lib', b'/usr/share', b'/usr/bin']) + b'; done\r')
    if not t.until(rb'\x1b\[\?1049h', 30):
        return 'fd が始まらない'
    for _ in range(rnd.randint(10, 60)):
        k = rnd.random()
        if k < 0.70:
            for _ in range(rnd.choice([1, 1, 3, 15])):
                t.send(rnd.choice(MOVE))
        elif k < 0.80:
            t.send(rnd.choice(VIEW))
        elif k < 0.86:
            t.resize(rnd.randint(15, 60), rnd.randint(60, 180))
        elif k < 0.93:
            x, y = rnd.randint(1, 60), rnd.randint(3, 14)
            b = rnd.choice([0, 64, 65])     # クリック・ホイール
            t.send(b'\x1b[<%d;%d;%dM\x1b[<%d;%d;%dm' % (b, x, y, b, x, y))
        else:
            t.send(b'\r')               # フォルダに入るか、less で開く
            t.read(0.4)
        t.read(rnd.choice([0.01, 0.05, 0.2, 0.5]))
    t.resize(33, 101)
    t.read(0.5)
    t.resize(40, 120)
    if not t.read(6):                   # 大きさが変われば、fd も less も描き直す
        return '画面が答えない: ' + t.probe()
    if rnd.random() < 0.3:
        return None                     # 急に切る（fd は動いたまま）
    for _ in range(3):
        t.send(b'q')
        t.read(0.5)
    return None


def http_load(stop):
    while not stop.is_set():
        try:
            urllib.request.urlopen('http://192.168.7.2/usr/bin/sh/sh.c', timeout=5).read()
        except OSError:
            pass
        stop.wait(0.2)


remote('mkdir -p /tmp/fdsoak')
last = uptime()
if last is None:
    sys.exit('つながりません')
print(f'seed {seed}, {minutes} 分, uptime {last} s', flush=True)
stop = threading.Event()
threading.Thread(target=http_load, args=(stop,), daemon=True).start()
end, n, slow = time.time() + minutes * 60, 0, 0
while time.time() < end:
    n += 1
    t0 = time.time()
    t = Term()
    try:
        why = session(t)
    except OSError as e:
        why = f'接続が切れた ({e})'
    t.close()
    t1 = time.time()
    tries = 0
    # 残った fd を止めてから、時計を見る（固まっていれば、ウォッチドッグの再起動まで待つ）
    now = None
    # MONOCS_STOP_APP が止めるのは 1 回に 1 つ（less の次に、その親の fd）なので、短く待って送り直す
    for _ in range(20):
        now = uptime(6)
        if now is not None:
            break
        tries += 1
        time.sleep(1)
    if now is None or now < last:
        print(f'** 再起動か固まり: {n} 回目、{why}、uptime {last} -> {now}\n最後のキー: {t.log[-40:]}')
        print(remote('dmesg | head -30; echo ==CRASH; cat /var/log/dmesg.crash'))
        sys.exit(1)
    if time.time() - t1 > 20:            # 固まらなくても、ssh の答えが遅いのは手がかり
        print(f'{time.strftime("%T")} {n} 回目: 操作 {t1 - t0:.0f} 秒の後、uptime の答えまで {time.time() - t1:.1f} 秒（答えなし {tries} 回）', flush=True)
    if why:
        slow += 1
        print(f'{time.strftime("%T")} {n} 回目: {why}（実機は動いている） {t.log[-8:]}', flush=True)
    last = now
stop.set()
print(f'{n} 回、再起動 0、画面が答えない {slow}、uptime {last} s')
