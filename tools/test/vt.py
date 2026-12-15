# 小さな端末の再現（テスト用）: CUP・ED・EL・SGR（無視）・?1049h/l・UTF-8 の幅（東アジアの全角は 2）。
# 2026-12-15 に、本物の ncurses が使うもの（CHA・VPA・ECH・REP・ICH・DCH・IL・DL・SU・SD・DECSTBM・タブ）を足した
import unicodedata, re

def width(ch):
    if unicodedata.combining(ch):
        return 0
    return 2 if unicodedata.east_asian_width(ch) in ('W', 'F') else 1

class VT:
    def __init__(self, rows=24, cols=80):
        self.rows, self.cols = rows, cols
        self.main = [[' '] * cols for _ in range(rows)]
        self.alt = None
        self.y = self.x = 0
        self.cursor = True
        self.top, self.bot = 0, rows - 1
        self.last = ' '

    @property
    def scr(self):
        return self.alt if self.alt is not None else self.main

    def feed(self, data: bytes):
        s = data.decode('utf-8', errors='replace')
        i = 0
        while i < len(s):
            c = s[i]
            if c == '\x1b':
                m = re.match(r'\x1b\[([?>]?)([0-9;]*)([A-Za-z@~])', s[i:])
                if m:
                    self.csi(m.group(1), m.group(2), m.group(3))
                    i += m.end()
                    continue
                # OSC（ESC ] … BEL か ESC \。窓の題名など）は画面に出ない（2026-12-13。Telescope が題名を書く）
                m = re.match(r'\x1b\][^\x07\x1b]*(\x07|\x1b\\)', s[i:])
                if m:
                    i += m.end()
                    continue
                if i + 1 < len(s) and s[i + 1] == '7':
                    self.dec_saved = (self.y, self.x)
                elif i + 1 < len(s) and s[i + 1] == '8':
                    self.y, self.x = getattr(self, 'dec_saved', (self.y, self.x))
                if i + 1 < len(s) and s[i + 1] in '78=>()':
                    i += 3 if s[i + 1] in '()' else 2
                    continue
                i += 1
                continue
            if c in '\r\n\b':
                self.pending = False
            if c == '\r':
                self.x = 0
            elif c == '\n':
                self.linefeed()
            elif c == '\t':
                self.x = min((self.x // 8 + 1) * 8, self.cols - 1)
            elif c == '\b':
                self.x = max(self.x - 1, 0)
            elif c in '\a\x00':
                pass
            else:
                w = width(c)
                if w == 0:
                    pass
                else:
                    if self.x + w > self.cols or getattr(self, 'pending', False):
                        self.pending = False
                        self.x = 0
                        self.linefeed()
                    self.scr[self.y][self.x] = c
                    self.last = c
                    if w == 2 and self.x + 1 < self.cols:
                        self.scr[self.y][self.x + 1] = ''
                    self.x += w
                    if self.x >= self.cols:
                        self.x = self.cols - 1
                        self.pending = True     # 右端の後の折り返しを保留する（xterm と同じ）
            i += 1

    def scroll_up(self, n, top=None):
        top = self.top if top is None else top
        for _ in range(n):
            del self.scr[top]
            self.scr.insert(self.bot, [' '] * self.cols)

    def scroll_down(self, n, top=None):
        top = self.top if top is None else top
        for _ in range(n):
            del self.scr[self.bot]
            self.scr.insert(top, [' '] * self.cols)

    def linefeed(self):
        if self.y == self.bot:
            self.scroll_up(1)
        elif self.y < self.rows - 1:
            self.y += 1

    def put_char(self, c):
        if self.x < self.cols:
            self.scr[self.y][self.x] = c
            self.x += 1
            if self.x >= self.cols:
                self.x = self.cols - 1
                self.pending = True

    def csi(self, priv, params, final):
        self.pending = False
        p = [int(v) if v else 0 for v in params.split(';')] if params else []
        if priv == '?':
            if 1049 in p:
                if final == 'h':
                    self.saved = (self.y, self.x)
                    self.alt = [[' '] * self.cols for _ in range(self.rows)]
                else:
                    self.alt = None
                    self.y, self.x = getattr(self, 'saved', (self.y, self.x))
            if 25 in p:
                self.cursor = final == 'h'
            return
        if priv == '>':
            return
        n = p[0] if p and p[0] else 1
        if final in 'Hf':
            self.y = max((p[0] if len(p) > 0 and p[0] else 1) - 1, 0)
            self.x = max((p[1] if len(p) > 1 and p[1] else 1) - 1, 0)
        elif final in 'ABCD':
            n = p[0] if p and p[0] else 1
            if final == 'A': self.y = max(self.y - n, 0)
            if final == 'B': self.y = min(self.y + n, self.rows - 1)
            if final == 'C': self.x = min(self.x + n, self.cols - 1)
            if final == 'D': self.x = max(self.x - n, 0)
        elif final == 'G' or final == '`':
            self.x = min(n - 1, self.cols - 1)
        elif final == 'd':
            self.y = min(n - 1, self.rows - 1)
        elif final == 'E':
            self.y = min(self.y + n, self.rows - 1); self.x = 0
        elif final == 'F':
            self.y = max(self.y - n, 0); self.x = 0
        elif final == 'X':
            for x in range(self.x, min(self.x + n, self.cols)):
                self.scr[self.y][x] = ' '
        elif final == 'b':
            for _ in range(n):
                self.put_char(self.last)
        elif final == 'P':
            row = self.scr[self.y]
            del row[self.x:self.x + n]
            row.extend([' '] * (self.cols - len(row)))
        elif final == '@':
            row = self.scr[self.y]
            for _ in range(n):
                row.insert(self.x, ' ')
            del row[self.cols:]
        elif final in 'LM':
            if self.top <= self.y <= self.bot:
                (self.scroll_down if final == 'L' else self.scroll_up)(n, self.y)
        elif final == 'S':
            self.scroll_up(n)
        elif final == 'T':
            self.scroll_down(n)
        elif final == 'r':
            self.top = (p[0] - 1) if p and p[0] else 0
            self.bot = (p[1] - 1) if len(p) > 1 and p[1] else self.rows - 1
            self.y = self.x = 0
        elif final == 'J':
            m = p[0] if p else 0
            if m == 2 or m == 3:
                for row in self.scr:
                    row[:] = [' '] * self.cols
            elif m == 0:
                for x in range(self.x, self.cols):
                    self.scr[self.y][x] = ' '
                for row in self.scr[self.y + 1:]:
                    row[:] = [' '] * self.cols
            elif m == 1:
                for row in self.scr[:self.y]:
                    row[:] = [' '] * self.cols
                for x in range(0, self.x + 1):
                    self.scr[self.y][x] = ' '
        elif final == 'K':
            m = p[0] if p else 0
            rng = range(self.x, self.cols) if m == 0 else range(0, self.x + 1) if m == 1 else range(self.cols)
            for x in rng:
                self.scr[self.y][x] = ' '
        elif final == 'n' and p and p[0] == 6:
            pass

    def text(self):
        return '\n'.join(''.join(r).rstrip() for r in self.scr)
