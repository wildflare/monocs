#!/usr/bin/env python3
# つなぎ直したとき、切れる前に打ちかけていた行が動かないか（実機。ssh と telnet）
#   NOS_HOST=… python3 tools/test/reconnect/run.py
# 打ちかけの行を残して切り、つなぎ直す: 行は動かずにそのまま出て、続きを打って Enter で 1 回だけ動く
import fcntl, os, pty, select, signal, struct, subprocess, sys, termios, time

HOST = os.environ['NOS_HOST']
KEY = os.environ.get('NOS_SSH_KEY', os.path.expanduser('~/.ssh/id_ecdsa_monocs'))
SSH = ['ssh', '-tt', '-i', KEY, '-o', 'BatchMode=yes', '-o', 'LogLevel=ERROR', 'monocs@' + HOST]
TELNET = ['telnet', HOST]


class Term:
    def __init__(self, argv):
        self.fd, s = pty.openpty()
        fcntl.ioctl(s, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
        self.p = subprocess.Popen(argv, stdin=s, stdout=s, stderr=s)
        os.close(s)

    def until(self, pat, sec):  # pat が出てから 0.5 秒まで（出なければ sec 秒まで）に届いたもの
        b, end = b'', time.time() + sec
        while time.time() < end:
            if select.select([self.fd], [], [], 0.1)[0]:
                try:
                    b += os.read(self.fd, 65536)
                except OSError:
                    break
                if pat in b:
                    end = min(end, time.time() + 0.5)
        return b

    def send(self, b):
        os.write(self.fd, b)

    def cut(self):              # 接続を急に切る
        self.p.kill()
        self.p.wait()
        os.close(self.fd)
        time.sleep(1.5)


def check(name, argv):
    bad = []
    t = Term(argv)
    if b'> ' not in t.until(b'> ', 8):
        bad.append('no prompt')
    t.send(b' echo PART$((1+1))IAL')
    t.until(b'IAL', 3)
    t.cut()
    t = Term(argv)
    got = t.until(b'IAL', 4)
    if b'PART2IAL' in got:
        bad.append('the half-typed line ran')
    if b'echo PART$((1+1))IAL' not in got:
        bad.append('the half-typed line is not shown')
    t.send(b'-more\r')
    got = t.until(b'PART2IAL-more', 4)
    if got.count(b'PART2IAL-more') != 1:
        bad.append('the line does not run after Enter: %r' % got)
    t.send(b'\x15')
    t.until(b'\0', 0.5)
    t.cut()
    print(f'reconnect {name}: ' + ('ok' if not bad else 'NG ' + ', '.join(bad)))
    return not bad


ok = check('ssh', SSH)
if HOST.startswith('192.168.7.'):   # Wi-Fi の telnet はログインを聞くので、USB だけ
    ok &= check('telnet', TELNET)
sys.exit(0 if ok else 1)
