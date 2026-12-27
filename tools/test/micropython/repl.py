#!/usr/bin/env python3
# MicroPython の REPL の公式の試験（tests/cmdline/repl_*）を、Linux 版は端末（pty）で、Monocs は「ssh -tt 実機 micropython」で
# 同じように打ち込んで、画面に出たものを比べる
#   NOS_HOST=192.168.7.2 python3 tools/test/micropython/repl.py [NAME...]    （先に /root/apps/micropython を送っておく）
import glob, os, pty, re, select, shlex, signal, subprocess, sys, time

root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
tests = os.path.join(root, "build/port/src/micropython/tests")
linux = [os.path.join(root, "build/port/micropython-linux")]
key = os.environ.get("NOS_SSH_KEY", os.path.expanduser("~/.ssh/id_ecdsa_monocs"))
SSH = ["ssh", "-q", "-tt", "-i", key, "root@" + os.environ.get("NOS_HOST", "192.168.7.2")]

def talk(cmd, lines, quiet):
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(tests)
        os.environ["TERM"] = "xterm"
        os.execvp(cmd[0], cmd)
    out = b""
    def get(until=None, limit=30):
        nonlocal out
        end, start = time.time() + limit, len(out)
        while time.time() < end:
            if select.select([fd], [], [], quiet)[0]:
                try:
                    out += os.read(fd, 4096)
                except OSError:
                    return
            elif until is None or until in out[start:]:
                return
    get(b">>> ")
    for l in lines:
        os.write(fd, l)
        get()
    os.write(fd, b"\x04")
    get(limit=3)
    os.kill(pid, signal.SIGHUP)
    os.waitpid(pid, 0)
    os.close(fd)
    s = out.decode("utf-8", "replace").replace("\r", "")
    s = re.sub(r"^MicroPython .*", "(banner)", s, flags=re.M)
    s = s.replace(linux[0] + ":", "micropython:")
    s = s.replace("^CTraceback", "Traceback")       # Linux の端末は、止めるキーを「^C」と出す
    return re.sub(r"0x[0-9a-f]{6,}", "ADDR", s)

# REPL に入る前に動かすファイル（repl_micropyinspect）
subprocess.run(SSH[:2] + SSH[3:] + ["mkdir -p /tmp/mprepl/cmdline; cat > /tmp/mprepl/cmdline/repl_micropyinspect"],
               stdin=open(tests + "/cmdline/repl_micropyinspect"), check=True)
bad = n = 0
for t in sorted(glob.glob(tests + "/cmdline/repl_*.py")):
    name = os.path.basename(t)
    if sys.argv[1:] and not any(a in name for a in sys.argv[1:]):
        continue
    raw = open(t, "rb").read().split(b"\n")[:-1]
    m = re.match(rb"# cmdline: *(.*)", raw[0])
    opts = m.group(1).decode().split() if m else []
    lines = [b"\x03" if b"{\\x03}" in l else re.sub(rb"{\\x(\d\d)}", lambda m: bytes([int(m.group(1), 16)]), l) + b"\n" for l in raw]
    a = talk(linux + opts, lines, 0.05)
    b = talk(SSH + ["cd /tmp/mprepl; " + shlex.join(["micropython"] + opts)], lines, 0.15)
    n += 1
    if a != b:
        bad += 1
        print("DIFF:", name)
        x, y = a.split("\n"), b.split("\n")
        k = next((i for i in range(min(len(x), len(y))) if x[i] != y[i]), min(len(x), len(y)))
        print("  Linux :", x[k:k + 3])
        print("  Monocs:", y[k:k + 3])
print("ok: REPL の試験 %d 個のうち %d 個が Linux と同じ" % (n, n - bad))
sys.exit(bad != 0)
