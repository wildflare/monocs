#!/usr/bin/env python3
"""乱数で作った BASIC のプログラムを、インタプリタだけ（BASIC_COMPILE=0）と、C に直したもの（=1）で動かして出力を比べる

  python3 native_test.py BASIC [本数 [種]] [--cc コマンド]     BASIC は Linux で作った basic
  python3 native_test.py --write DIR [本数 [種]]              プログラムと、BASIC の代わりに実機で動かすためのファイルを作る
"""
import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

INTS, SNGS, DBLS, STRS = ["I", "J", "K%", "L%"], ["A", "B", "C!", "X"], ["D#", "E#"], ["S$", "T$"]


class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.depth = 0
        self.lines, self.subs = [], []
        self.loops = []

    def pick(self, *a):
        return self.r.choice(a)

    def number(self):
        r = self.r
        return self.pick(str(r.randint(0, 9)), str(r.randint(0, 300)), f"{r.random() * 10:.3f}", "0.5", ".25", "32767", "100000",
                         "1E10", "2#", "1.5#", "&HFF", "3E37", "-1", "7")

    def index(self):
        return self.pick("I MOD 5", "ABS(J) MOD 5", str(self.r.randint(0, 6)), "K%", "INT(ABS(B)) MOD 7", "(I AND 3)")

    def num(self, d=3):
        r = self.r
        if d == 0 or r.random() < 0.25:
            k = r.random()
            if k < 0.3:
                return self.number()
            if k < 0.9:
                return self.pick(*INTS, *SNGS, *DBLS)
            return self.pick(f"M({self.index()})", f"N%({self.index()},{self.index()})", "FNF(2)")
        a, b = self.num(d - 1), self.num(d - 1)
        k = r.random()
        if k < 0.5:
            return f"({a}{self.pick('+', '-', '*', '+', '-', '*', '/')}{b})"
        if k < 0.58:
            return f"({a} {self.pick('MOD', chr(92))} {b})"
        if k < 0.66:
            return f"({a} {self.pick('AND', 'OR', 'XOR', 'EQV', 'IMP')} {b})"
        if k < 0.76:
            return f"({a}{self.pick('<', '>', '=', '<=', '>=', '<>')}{b})"
        if k < 0.9:
            return f"{self.pick('ABS', 'INT', 'FIX', 'SGN', 'CINT', 'CSNG', 'CDBL', 'SQR', 'SIN', 'ATN', 'COS', 'EXP', 'LOG')}({a})"
        if k < 0.93:
            return f"{self.pick('NOT ', '-')}{a}"
        if k < 0.95:
            return f"({a}^{self.pick('2', '3', '.5', b)})"
        if k < 0.97:
            return self.pick(f"LEN({self.str(d - 1)})", f"VAL({self.str(d - 1)})", f"INSTR({self.str(d - 1)},{self.str(0)})",
                             f"({self.str(d - 1)}{self.pick('<', '=', '>')}{self.str(d - 1)})")
        return self.pick(f"FNF({a})", f"FNG({a},{b})")

    def small(self):
        return self.pick("I MOD 5+1", "2", "3", "ABS(J) MOD 4+1")

    def str(self, d=2):
        if d == 0 or self.r.random() < 0.35:
            return self.pick(*STRS, '"abc"', '"日本語"', '""', '"12.5"', "U$(2)", f"U$({self.index()})")
        return self.pick(f"{self.str(d - 1)}+{self.str(d - 1)}", f"LEFT$({self.str(d - 1)},{self.small()})",
                         f"RIGHT$({self.str(d - 1)},{self.small()})", f"MID$({self.str(d - 1)},{self.small()},{self.small()})",
                         f"STR$({self.num(1)})", f"CHR$(65+{self.small()})", f"HEX$({self.small()})", f"FNS$({self.str(d - 1)})")

    def assign(self):
        k = self.r.random()
        if k < 0.65:
            v = self.pick(*INTS, *SNGS, *SNGS, *DBLS)
            return f"{v}={self.num()}"
        if k < 0.8:
            return f"{self.pick(*STRS, 'U$(' + self.index() + ')')}=LEFT$({self.str()},12)"
        return f"{self.pick(f'M({self.index()})', f'N%({self.index()},{self.index()})')}={self.num(2)}"

    def show(self):
        return "PRINT " + ";".join(self.pick(self.pick(*INTS, *SNGS, *DBLS), self.num(2), self.str(1), "ERR") for _ in range(3))

    def simple(self):
        k = self.r.random()
        if k < 0.6:
            return self.assign()
        if k < 0.87:
            return self.show()
        return self.pick(f"SWAP {self.pick('A', 'B', 'M(1)')},{self.pick('X', 'M(2)', 'C!')}", "SWAP I,J", "SWAP S$,U$(1)", "READ A", "READ I,S$",
                         "RESTORE", f"PSET ({self.small()},{self.small()}),3", f"A=POINT({self.small()},{self.small()})",
                         "GOSUB 9000", "GOSUB 9100", "ON I GOSUB 9000,9100", "ERASE V:DIM V(3)", "V(I MOD 5)=B", 'MID$(S$,1,1)="z"')

    def condition(self):
        return self.pick(self.num(2), f"{self.num(1)}<{self.num(1)}", self.near(), self.near(), f"{self.near()} OR {self.near()}", f"{self.num(1)}>{self.num(1)} AND {self.num(1)}<{self.num(1)}",
                         f"{self.str(1)}={self.str(1)} OR I>3")

    def near(self):             # 等しくなりやすい比べ
        return f"{self.pick('I', 'J', 'K%', 'A', 'X', 'I MOD 3', 'J-I')}{self.pick('<', '>', '=', '<=', '>=', '<>')}{self.r.randint(-1, 4)}"

    def state(self):
        return "PRINT I;J;K%;A;B;X;D#;S$:Q9=Q9+1:IF Q9>60 THEN END"

    def block(self, n, depth):
        for _ in range(n):
            k = self.r.random()
            if depth and k < 0.22:
                v = self.pick(*[x for x in ("I", "J", "K%", "A", "X", "D#") if x not in self.loops] or ["Q"])
                a, b = self.r.randint(-3, 5), self.r.randint(-3, 9)
                step = self.pick("", "", "", " STEP 2", " STEP -1", " STEP .5", " STEP 1.25", " STEP S")
                if step == " STEP -1":
                    a, b = b, a
                self.lines.append(f"FOR {v}={a} TO {self.pick(str(b), str(b) + '.5', f'{b}+0')}{step}:{self.state()}")
                self.loops.append(v)
                self.block(self.r.randint(1, 3), depth - 1)
                self.loops.pop()
                self.lines.append(self.pick("NEXT", f"NEXT {v}", f"IF {self.condition()} THEN NEXT {v}:{self.simple()} ELSE NEXT {v}"))
            elif depth and k < 0.3:
                w = f"W{depth}"
                self.lines.append(f"{w}=0")
                self.lines.append(f"WHILE {w}<{self.r.randint(0, 6)}:{w}={w}+1:{self.state()}")
                self.block(self.r.randint(1, 2), depth - 1)
                self.lines.append("WEND")
            elif k < 0.4:
                self.lines.append(f"IF {self.condition()} THEN {self.simple()} ELSE {self.simple()}")
            elif k < 0.46:
                self.lines.append(f"IF {self.condition()} THEN IF {self.condition()} THEN {self.simple()} ELSE {self.simple()} ELSE {self.simple()}")
            elif k < 0.52:
                self.lines.append(f"IF {self.condition()} THEN @2 ELSE @1")
                self.lines += [self.simple(), self.simple()]
            elif k < 0.56:
                self.lines.append(f"ON {self.num(1)} GOTO @1,@2")
                self.lines += [self.simple(), self.simple()]
            else:
                self.lines.append(":".join(self.simple() for _ in range(self.r.randint(1, 3))))

    def program(self):
        self.block(self.r.randint(6, 16), 3)
        out = ["10 DEFINT I-J:DIM M(5),N%(4,5),V(3),U$(6)", "20 DEF FNF(X)=X*2+A:DEF FNG(A,B)=FNF(A)-B+X", '30 DEF FNS$(S$)="<"+S$+T$+">"',
               "40 S=1.5:A=2:B=.75:X=7:I=1:D#=1/3#:S$=\"key\""]
        if self.r.random() < 0.85:
            out.append("50 ON ERROR GOTO 9500")
        for i, s in enumerate(self.lines):
            no = 100 + i * 10
            out.append(f"{no} {s}".replace("@1", str(no + 10)).replace("@2", str(no + 20)))
        end = 100 + len(self.lines) * 10
        out += [f"{end} REM", f"{end + 10} REM", f"{end + 20} PRINT I;J;K%;L%;A;B;C!;X;D#;E#;S$;T$:END",
                "9000 A=A+1:IF A>50 THEN A=0:RETURN", "9010 RETURN", "9100 FOR L%=1 TO 3:B=B+L%:NEXT:RETURN",
                "9500 Z=Z+1:IF Z>40 THEN PRINT \"MANY\":END", "9510 PRINT \"E\";ERR;ERL:RESUME NEXT",
                '9600 DATA 1,2,x,3.5,4,"y,z",7']
        return "\n".join(out) + "\n"


def run(basic, path, mode, cc):
    env = dict(os.environ, BASIC_COMPILE=str(mode), BASIC_GRAPHICS="none", TZ="JST-9", LANG="C.UTF-8")
    if cc:
        env["BASIC_CC"] = cc
    try:
        p = subprocess.run([basic, path], stdin=subprocess.DEVNULL, capture_output=True, env=env, timeout=5)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as e:
        return "timeout", b"", b""      # 止まらないプログラムは比べない（数だけ出す）


def main():
    args = sys.argv[1:]
    cc = None
    if "--cc" in args:
        i = args.index("--cc")
        cc = args[i + 1]
        del args[i:i + 2]
    if args[0] == "--write":
        os.makedirs(args[1], exist_ok=True)
        n, seed = int(args[2]), int(args[3])
        for k in range(seed, seed + n):
            open(f"{args[1]}/t{k}.bas", "w").write(Gen(k).program())
        return 0
    basic, n, seed = args[0], int(args[1]) if len(args) > 1 else 100, int(args[2]) if len(args) > 2 else 1
    bad = errors = endless = 0
    with tempfile.TemporaryDirectory() as d, ThreadPoolExecutor(3) as pool:
        def one(k):
            path = f"{d}/t{k}.bas"
            open(path, "w").write(Gen(k).program())
            return k, path, run(basic, path, 0, cc), run(basic, path, 1, cc)
        for k, path, a, b in pool.map(one, range(seed, seed + n)):
            errors += b"\nE " in a[1]
            endless += a[0] == "timeout"
            if a != b:
                bad += 1
                if bad <= 5:
                    print(f"NG: 種 {k}（{a[0]}・{b[0]}）")
                    x, y = a[1].decode(errors="replace").split("\n"), b[1].decode(errors="replace").split("\n")
                    for i in range(max(len(x), len(y))):
                        if x[i:i + 1] != y[i:i + 1]:
                            print(f"  {i + 1} 行目: {x[i:i + 1]} / {y[i:i + 1]}")
                            break
                    print(b[2].decode(errors="replace")[:600])
    print(f"{'NG' if bad else 'ok'}: basic を C に直した結果 {n} 本（違い {bad}、エラーの処理を通るもの {errors}、止まらないもの {endless}）")
    return bad != 0 or endless * 20 > n


if __name__ == "__main__":
    sys.exit(main())
