#!/usr/bin/env python3
# KEY（今押しているキー）と MOUSE を、Windows Terminal の代わりの端末（pty）で: 押す・放す、INKEY$ との両立、Ctrl-C、終わりに元へ戻すか
#   python3 key_test.py BASIC
import os, pty, re, select, sys, time

class Session:
    def __init__(s, cmd, support=True):
        s.pid, s.fd = pty.fork()
        if not s.pid:
            os.execvpe(cmd, [cmd], {**os.environ, "BASIC_GRAPHICS": "none", "TERM": "xterm"})
        s.support, s.mode, s.text, s.log, s.modes = support, False, "", [], set()
        s.wait("Ok")
    def pump(s, sec=0.02):
        if not select.select([s.fd], [], [], sec)[0]:
            return
        d = os.read(s.fd, 4096).decode()
        for m in re.finditer(r"\033\[\?9001([hl])|\033\[\?9001(\$p)|\033\[(c)|\033\[\?(1003|1006|1016)([hl])|\033\[\?(1016)\$p|\033\[(16t)", d):
            if m[1] and s.support:
                s.mode = m[1] == "h"
                s.log.append(m[1])
            elif m[2]:
                s.send("\033[?9001;%d$y" % (s.support and (1 if s.mode else 2)))
            elif m[3]:
                s.send("\033[?61;6;22c")
            elif m[4]:
                (s.modes.add if m[5] == "h" else s.modes.discard)(m[4])
            elif m[6]:
                s.send("\033[?1016;%d$y" % (2 if s.support else 0))
            elif m[7]:
                s.send("\033[6;20;10t")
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
    def mouse(s, b, x, y, up=False): s.send("\033[<%d;%d;%d%s" % (b, x, y, "m" if up else "M"))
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

SHOW = """
10 SCREEN 3:PRINT "S":P$=""
20 A$=STR$(MOUSE(0))+STR$(MOUSE(1))+STR$(MOUSE(2))+STR$(MOUSE(3)):IF A$<>P$ THEN PRINT "[";A$;"]":P$=A$
30 K$=INKEY$:IF K$<>"" THEN PRINT "k";ASC(K$);K$
40 IF K$="K" THEN A=KEY(0)
50 IF K$<>"q" THEN 20
"""
for dots in True, False:                # 位置が点で届く端末（1 文字は 10×20 点）と、文字の数で届く端末
    how = "（点）" if dots else "（文字）"
    at = lambda x, y: (x * 10 + 6, y * 20 + 11) if dots else (x + 1, y + 1)
    s = Session(sys.argv[1], support=dots)
    s.program(SHOW)
    check("MOUSE" + how + " 動く前は -1", s.wait(r"\[-1-1 0 0\]"), s.seen)
    s.mouse(35, *at(10, 5)); check("MOUSE" + how + " 動かす", s.wait(r"\[ 84 88 0 0\]"), s.seen)
    s.mouse(0, *at(10, 5)); check("MOUSE" + how + " 左を押す", s.wait(r"\[ 84 88-1 0\]"), s.seen)
    s.mouse(32, *at(11, 5)); check("MOUSE" + how + " 押したまま動かす", s.wait(r"\[ 92 88-1 0\]"), s.seen)
    s.mouse(0, *at(11, 5), True); check("MOUSE" + how + " 放す", s.wait(r"\[ 92 88 0 0\]"), s.seen)
    s.mouse(2, *at(11, 5)); s.mouse(2, *at(11, 5), True); check("MOUSE" + how + " すぐ放した右", s.wait(r"\[ 92 88 0-1\]", r"\[ 92 88 0 0\]"), s.seen)
    s.mouse(65, *at(11, 5)); s.mouse(35, *at(300, 90)); check("MOUSE" + how + " 絵の外は端", s.wait(r"\[ 639 399 0 0\]"), s.seen)
    s.send("\033[Ca"); check("MOUSE" + how + " INKEY$ も使える", s.wait("k 28", "k 97 a"), s.seen)
    if dots:
        s.send("K"); s.idle(0.3); s.key(66, 1, 98); s.mouse(35, *at(1, 1)); s.key(81, 1, 113)
        check("MOUSE KEY と一緒に", s.wait("k 98 b", r"\[ 12 24 0 0\]", "Ok"), s.seen)
    else:
        s.send("q"); s.wait("Ok")
    s.mouse(35, *at(3, 3)); s.idle(0.3)
    check("MOUSE" + how + " 終わったら元に戻す", not s.modes and s.closed_mode(), s.modes)
    s.close()
    s = Session(sys.argv[1], support=dots)
    s.program("10 A=MOUSE(0):SLEEP 9"); s.idle(0.5)
    s.send("\x03"); check("MOUSE" + how + " Ctrl-C", s.wait("Break", "Ok") and (s.idle(0.3) or not s.modes), (s.seen, s.modes))
    s.send("PRINT 1+1\r"); check("MOUSE" + how + " その後の行の入力", s.wait(r" 2\s"), s.seen)
    s.close()
sys.exit(bad > 0)
