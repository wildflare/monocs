#!/usr/bin/env python3
# PLAY を端末（pty）で: 曲の速さで少しずつ送るか、Ctrl-C ですぐ止まるか
#   python3 play_test.py BASIC
import os, pty, re, select, sys, time

def session(cmd, line, until, keys=None):       # → [(時刻, 届いた文字)]。keys は (秒, 送る文字)
    pid, fd = pty.fork()
    if not pid:
        os.execvpe(cmd, [cmd], {**os.environ, "BASIC_GRAPHICS": "none", "TERM": "xterm"})
    got, text = [], ""
    def read(done, sec):
        nonlocal text
        end = time.time() + sec
        while time.time() < end and not done():
            if select.select([fd], [], [], 0.02)[0]:
                s = os.read(fd, 4096).decode()
                got.append((time.time(), s))
                text += s
    read(lambda: "Ok" in text, 5)
    got, text = [], ""
    os.write(fd, line.encode() + b"\r")
    if keys:
        read(lambda: False, keys[0])
        got.append((time.time(), "KEY"))
        os.write(fd, keys[1].encode())
    read(lambda: re.search(until, text), 10)
    os.close(fd)
    os.waitpid(pid, 0)
    return got

bad = 0
def check(name, ok, info=""):
    global bad
    bad += not ok
    print(("ok: " if ok else "NG: ") + "basic PLAY " + name, "" if ok else info)

when = lambda got, pat: [t for t, s in got for _ in re.findall(pat, s)]
got = session(sys.argv[1], 'PLAY "T240L4CDEFGABO5C"', r"\nOk")       # 1 音 0.25 秒、全部で 2 秒
n, end = when(got, r",~"), when(got, "Ok")[-1]
check("8 音を曲の速さで送る（0.2 秒先まで）", len(n) == 8 and abs(n[7] - n[0] - 1.55) < 0.15 and abs(end - n[0] - 1.8) < 0.15,
      [round(t - n[0], 2) for t in n + [end]])
got = session(sys.argv[1], 'PLAY "T60L1CDE"', "Break|Ok", (0.5, "\x03"))
key, stop = when(got, "KEY")[0], when(got, "Break|Ok")
check("Ctrl-C ですぐ止まる", stop and stop[0] - key < 0.3 and len(when(got, r",~")) == 1, got)
sys.exit(bad > 0)
