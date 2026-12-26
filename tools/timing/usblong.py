#!/usr/bin/env python3
# USB で受け取る間の main（コア 0）の、まれな遅れを長く数える（実機。2026-12-27。版どうしの比べ）
#   python3 tools/timing/usblong.py [-b] [-i 間隔] [秒] [US]
# 既定 600 秒。US = 3 マイクロ秒以上の回を、時刻（dmesg と同じ、起動からの秒）と一緒に出す。負荷は TCP のエコー
# （ポート 7）を送り続ける。-b: 4 秒送って 1 秒休む、をつなぎ直して繰り返す（通信の始まりと終わりを、プログラムの
# 実行中に入れる）。
# -i 1001: OS の 10ms ごとのタイマーと 1ms の間隔は同じ時計で動くので、起きる時刻とタイマーのずれは測る間ずっと同じ。
# 間隔を 1001 マイクロ秒にすると、ずれが少しずつ動いて、約 10 秒ですべての並びを通る。
# 遅れた回ごとに、いちばん近い通信の始まり・終わりからの時間も出す
import os, re, socket, subprocess, sys, threading, time

HOST = '192.168.7.2'
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NOS = [sys.executable, ROOT + '/tools/uart/nos.py']
os.environ['NOS_HOST'] = HOST
args = sys.argv[1:]
burst = '-b' in args
args = [a for a in args if a != '-b']
interval = '1000'
if '-i' in args:
    k = args.index('-i')
    interval = args[k + 1]
    del args[k:k + 2]
sec, us = int(args[0]) if args else 600, args[1] if len(args) > 1 else '3'
total, marks, done = 0, [], False


def nos(*a):
    return subprocess.run(NOS + list(a), stdout=subprocess.PIPE, text=True).stdout


def echo(end):
    s = socket.create_connection((HOST, 7), 10)
    s.settimeout(None)
    marks.append(('start', time.time()))

    def rx():
        global total
        while b := s.recv(65536):
            total += len(b)
    t = threading.Thread(target=rx)
    t.start()
    d = bytes(65536)
    while time.time() < end and not done:
        s.sendall(d)
    marks.append(('stop', time.time()))
    s.shutdown(socket.SHUT_WR)
    t.join(20)
    marks.append(('close', time.time()))
    s.close()


def load():
    while not done:
        echo(time.time() + (4 if burst else sec + 4))
        if not done:
            time.sleep(1)


nos('push', ROOT + '/tools/timing/latency.c', '/tmp/latency.c')
print(nos('cmd', ' run /tmp/latency.c -D 1 > /dev/null; uname -r; uptime'), end='')
th, off, late = threading.Thread(target=load), 0.0, []
p = subprocess.Popen(NOS + ['--timeout', str(sec + 60), 'cmd', f' run /tmp/latency.c -i {interval} -D {sec} -e {us}'],
                     stdout=subprocess.PIPE, text=True)
for line in p.stdout:
    print(line, end='', flush=True)
    if m := re.search(r'starts at ([\d.]+)', line):
        off = time.time() - float(m[1])     # 実機の時刻との差（数 ms の誤差）
        th.start()
    if m := re.search(r'late ([\d.]+) us at ([\d.]+)', line):
        late.append((float(m[2]) + off, m[1]))
done = True
th.join()
print(f"  echo {total / sec / 1e6:.1f} MB/s each way, {sum(k == 'start' for k, _ in marks)} connections")
for t, u in late[:0 if len(late) > 20 else None]:
    k, m = min(marks, key=lambda x: abs(x[1] - t))
    print(f'    late {u} us: {(t - m) * 1000:+.0f} ms from the {k} of a connection')
print(nos('cmd', ' uptime; dmesg | tail -n 3; rm /tmp/latency.c'), end='')
