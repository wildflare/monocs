#!/usr/bin/env python3
# KEY（今押しているキー）を、Windows Terminal の代わりの端末（pty）で: 押す・放す、INKEY$ との両立、Ctrl-C、終わりに元へ戻すか
#   python3 key_test.py BASIC
import os, pty, re, select, sys, time

class Session:
    def __init__(s, cmd, support=True):
        s.pid, s.fd = pty.fork()
        if not s.pid:
            os.execvpe(cmd, [cmd], {**os.environ, "BASIC_GRAPHICS": "none", "TERM": "xterm"})
        s.support, s.mode, s.text, s.log = support, False, "", []
        s.wait("Ok")
    def pump(s, sec=0.02):
        if not select.select([s.fd], [], [], sec)[0]:
            return
        d = os.read(s.fd, 4096).decode()
        for m in re.finditer(r"\033\[\?9001([hl])|\033\[\?9001(\$p)|\033\[(c)", d):
            if m[1] and s.support:
                s.mode = m[1] == "h"
                s.log.append(m[1])
            elif m[2]:
                s.send("\033[?9001;%d$y" % (s.support and (1 if s.mode else 2)))
            elif m[3]:
                s.send("\033[?61;6;22c")
        s.text += re.sub(r"\033\[[?0-9;$]*[A-Za-z]", "", d)
    def wait(s, *pats, sec=5):                  # 全部が（どの順でも）出るまで
        end, found = time.time() + sec, lambda: all(re.search(p, s.text) for p in pats)
        while time.time() < end and not found():
            s.pump()
        ok = found()
        s.seen, s.text = s.text, ""
        return ok
    def idle(s, sec):
        end = time.time() + sec
        while time.time() < end:
            s.pump()
    def closed_mode(s):                         # 元に戻したか（Ok を出してから戻す）
        end = time.time() + 2
        while s.mode and time.time() < end:
            s.pump()
        return not s.mode
    def close(s):
        os.close(s.fd)
        os.waitpid(s.pid, 0)
    def send(s, t): os.write(s.fd, t.encode())
    def key(s, vk, on, uc=0, cs=0): s.send(f"\033[{vk};0;{uc};{on};{cs};1_")
    def program(s, text):
        for l in ["NEW"] + text.strip().split("\n"):
            s.send(l + "\r")
        s.idle(0.4)
        s.text = ""
        s.send("RUN\r")

bad = 0
def check(name, ok, info=""):
    global bad
    bad += not ok
    print(("ok: " if ok else "NG: ") + "basic KEY " + name, "" if ok else info)

SHOW = """
10 PRINT "S";KEY(0):P$=""
20 A$=STR$(KEY(28))+STR$(KEY(29))+STR$(KEY(ASC("a"))):IF A$<>P$ THEN PRINT "[";A$;"]":P$=A$
30 K$=INKEY$:IF K$<>"" THEN PRINT "k";ASC(K$);K$
40 IF K$<>"q" THEN 20
"""
s = Session(sys.argv[1])
s.program(SHOW)
check("対応している端末がわかる", s.wait("S-1", r"\[ 0 0 0\]"), s.seen)
s.key(13, 0)                                                    # RUN の Enter を放した
s.key(39, 1); check("右を押す", s.wait(r"\[-1 0 0\]"), s.seen)
s.key(39, 1); s.key(39, 1); s.key(37, 1); check("左も一緒に", s.wait(r"\[-1-1 0\]"), s.seen)
s.key(39, 0); check("右だけ放す", s.wait(r"\[ 0-1 0\]"), s.seen)
s.key(37, 0); check("左も放す", s.wait(r"\[ 0 0 0\]"), s.seen)
s.key(65, 1, 97); check("文字のキー。INKEY$ にも入る", s.wait(r"\[ 0 0-1\]", "k 97 ?a"), s.seen)
s.key(65, 0); s.wait(r"\[ 0 0 0\]")
s.key(65, 1, 97); s.key(65, 0); check("すぐ放しても見逃さない", s.wait(r"\[ 0 0-1\]"), s.seen)
s.key(0, 1, 0x65E5); check("日本語（IME からの文字）", s.wait("日"), s.seen)
s.send("貼"); check("そのままの文字（貼り付け）", s.wait("貼"), s.seen)
s.key(81, 1, 113); s.key(81, 0, 113)
check("終わったら元に戻し、残りの知らせを打ち込まない", s.wait("Ok") and s.closed_mode() and s.log == ["h", "l"], (s.seen, s.log))
s.send("PRINT 1+1\r"); check("その後の行の入力", s.wait(r" 2\s"), s.seen)

s.program("10 A=KEY(32):I=I+1\n20 GOTO 20"); s.idle(1.5)        # C に直した後も
s.key(67, 1, 3, 8); check("計算し続けていても Ctrl-C で止まる", s.wait(r"(?s)Break.*Ok") and s.closed_mode(), (s.seen, s.log))
s.program("10 A=KEY(32):SLEEP 9"); s.idle(0.5)
s.key(67, 1, 3, 8); check("SLEEP の途中の Ctrl-C", s.wait("Break", sec=1), s.seen)

s.close()
s = Session(sys.argv[1], support=False)
s.program(SHOW)
check("対応していない端末では KEY(0) が 0", s.wait(r"S 0"), s.seen)
s.send("\033[C"); check("INKEY$ はふつうに使える", s.wait("k 28"), s.seen)
s.send("q"); s.wait("Ok")
s.close()
sys.exit(bad > 0)
