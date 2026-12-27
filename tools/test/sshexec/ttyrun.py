#!/usr/bin/env python3
# ttyprobe を端末につないで動かし、決まった順に打って、P: の行と終わりの値を出す
#   python3 ttyrun.py local PROBE        Linux の pty で
#   python3 ttyrun.py ssh HOST PROBE     実機に ssh -tt で（NOS_SSH_KEY）
import fcntl, os, pty, re, select, signal, struct, sys, termios, time

def run(argv, size, script):
    pid, fd = pty.fork()
    if pid == 0:
        signal.signal(signal.SIGINT, signal.SIG_DFL)    # シェルの & で流すと、無視のまま受け継ぐ
        time.sleep(0.3)                 # 大きさが決まってから始める
        t = termios.tcgetattr(0)
        t[0] |= 0x4000                  # IUTF8（Backspace で 1 文字ずつ消す。ふつうの端末と同じ）
        termios.tcsetattr(0, termios.TCSANOW, t)
        os.environ["TERM"] = "xterm-256color"
        os.execvp(argv[0], argv)
    def resize(rows, cols):
        fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    resize(*size)
    out, at, end = b"", 0, time.time() + 40
    while time.time() < end:
        if select.select([fd], [], [], 0.05)[0]:
            try:
                d = os.read(fd, 65536)
            except OSError:
                break
            if not d:
                break
            out += d
        if script and (p := out.find(script[0][0], at)) >= 0:
            at = p + len(script[0][0])
            what = script.pop(0)[1]
            time.sleep(0.1)
            resize(*what) if isinstance(what, tuple) else os.write(fd, what)
    st = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
    return re.findall(rb"P: [^\r\n]*\r\n", out), 128 - st if st < 0 else st

def main():
    ssh = sys.argv[1] == "ssh"
    key = os.path.expanduser(os.environ.get("NOS_SSH_KEY", "~/.ssh/id_ecdsa_monocs"))
    def argv(cmd):
        return ["ssh", "-tt", "-q", "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes", "-i", key, "monocs@" + sys.argv[2], cmd] \
            if ssh else ["sh", "-c", cmd]
    for cmd, size, script in [
        (sys.argv[-1] if ssh else "exec " + sys.argv[-1], (31, 101), [
            (b"P: ready line\r\n", "あいう\x7f\x7fx\r".encode()), (b"P: ready raw\r\n", "あ\x03\x13\r".encode()),
            (b"P: ready size\r\n", (40, 120)), (b"P: ready int\r\n", b"junk\x03"), (b"P: ready last\r\n", b"ok\r")]),
        ("[ -t 0 ] && [ -t 1 ] && echo P: tty; echo P: start; sleep 30; echo P: not here", (31, 101), [(b"P: start\r\n", b"\x03")]),
    ]:
        lines, st = run(argv(cmd), size, script)
        sys.stdout.write(b"".join(lines).decode().replace("\r\n", "\n"))
        print("S: status", st)

main()
