#!/usr/bin/env python3
# mdv の画面の試験: 乱数で作った文書を、乱数のキーで動かし、
#   - 1 つ打つたびの画面（端末に送ってもらい、出てきた行だけを描いたもの）が、Ctrl-L で全部を描き直したものと同じか
#   - 窓の大きさを変えても落ちず、見えている場所がずれないか、終わりに端末を元に戻すか
#   view_test.py MDV [数 [種]]
import sys, os, random, time, tempfile, concurrent.futures as cf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, screen

def png(path, r):
    from PIL import Image
    w, h = r.randint(1, 900), r.randint(1, 700); y, x = np.mgrid[0:h, 0:w]
    a = np.stack([x * 255 // w, y * 255 // h, (x ^ y) & 255], 2).astype(np.uint8) if r.random() < .6 else np.full((h, w, 3), r.randrange(256), np.uint8)
    im = Image.fromarray(a)
    if r.random() < .3: im.putalpha(r.randrange(256))
    im.save(path)

WORDS = ['日本語', '長い文章', 'word', 'hello', '、', '。', '「括弧」', 'a', 'とても', '**太字**', '*it*', '`code x`', '[リンク](b.md)', '[見出し](#見出し-1)', '<br>', '&amp;', 'https://example.com/x', '![絵](p0.png)', '![x](none.png)', '~~del~~', 'x' * 45, '\n', '\\*', '🎉', 'é']
def chart(r):
    num = lambda: r.choice([str(r.randint(0, 9)), '%.2f' % r.uniform(-50, 200), str(r.randint(0, 10**7)), '1e%d' % r.randint(-9, 12), '-3', 'x'][:5 + (r.random() < .1)])
    name = lambda: r.choice(['a', '日本', '"長い 名前 です"', 'word' * 9, '""'])
    s = [r.choice(['pie', 'pie showData', 'pie title 円', 'xychart-beta', 'xychart', 'xychart-beta horizontal', 'graph TD'])]
    if s[0].startswith('pie'): s += [f'"{name().strip(chr(34))}" : {num().lstrip("-")}' for _ in range(r.randint(0, 14))]
    else:
        n = r.choice([1, 2, 5, 12, 60]); nums = lambda: '[' + ', '.join(num() for _ in range(r.choice([n, n, 3]))) + ']'
        s += [r.choice(['x-axis [' + ', '.join(name() for _ in range(n)) + ']', 'x-axis 題 0 --> 10', '%% c', 'title "題"'])]
        s += [r.choice(['y-axis 値 0 --> 100', 'y-axis -5 --> 7.5', 'y-axis y', ''])] + [r.choice(['bar ', 'line ', 'bar "系列" ']) + nums() for _ in range(r.randint(1, 4))]
    return '```mermaid\n' + '\n    '.join(s) + '\n```'
def shapes(mdv):
    """グラフの形: 円の広さの割合、棒の高さ、名前と目盛りの場所"""
    with tempfile.TemporaryDirectory() as d:
        open(f'{d}/a.md', 'w').write('```mermaid\npie\n"A" : 60\n"B" : 30\n"C" : 10\n```\n')
        open(f'{d}/b.md', 'w').write('```mermaid\nxychart-beta\nx-axis [p, q, r]\ny-axis 0 --> 40\nbar [10, 20, 40]\n```\n')
        run = screen.Run([mdv, f'{d}/a.md'], 80, 30); run2 = screen.Run([mdv, f'{d}/b.md'], 80, 30)
        try:
            open(f'{d}/c.md', 'w').write('word ' * 200); wide = screen.Run([mdv, f'{d}/c.md'], 80, 20); wide.start()
            for cols in (160, 50, 100): wide.resize(cols, 20); n = len(wide.t.lines()[0][:-1].rstrip()); assert cols - 8 < n < cols, ('窓の幅に合わない', cols, n)
            assert wide.quit() == 0
            run.start(); im = run.t.img; n = {v: int((im == v).sum()) for v in np.unique(im) if v > 0x181818}; big = sorted(n.values())[-3:]; all_ = sum(big)
            assert [round(b / all_, 1) for b in big] == [.1, .3, .6], ('円の割合', big)
            rows = {w: next(y for y, l in enumerate(run.t.lines()) if w in l) for w in ('A  60%', 'B  30%', 'C  10%')}
            assert run.t.lines()[rows['A  60%']].index('A') > 30 > run.t.lines()[rows['B  30%']].index('B') and rows['C  10%'] < rows['B  30%'], '名前の場所'
            run2.start(); im = run2.t.img; bar = np.bincount(im[im > 0x606060]).argmax(); tall = [int((im[:, x] == bar).sum()) for x in range(im.shape[1])]
            tops = [g for g in sorted(set(tall)) if tall.count(g) > 30 and g > 3]
            assert len(tops) == 3 and abs(tops[1] / tops[0] - 2) < .1 and abs(tops[2] / tops[0] - 4) < .15, ('棒の高さ', tops)
            assert [l.split()[0] for l in run2.t.lines()[:-1] if l.split() and l.split()[0].isdigit()] == ['40', '30', '20', '10', '0'], '目盛り'
            assert run.quit() == run2.quit() == 0
        except (AssertionError, StopIteration) as e: return repr(e)
        finally: run.kill(); run2.kill()
def words(r, n): return ' '.join(r.choice(WORDS) for _ in range(r.randint(1, n)))
def one_line(r, n): return words(r, n).replace('\n', ' ')
def document(r):
    s = []
    for _ in range(r.randint(3, 45)):
        k = r.randrange(12)
        if k == 0: s.append('#' * r.randint(1, 6) + ' ' + r.choice(['見出し 1', '見出し', 'Title & `x`', one_line(r, 3)]))
        elif k == 1: s.append('\n'.join('  ' * r.randint(0, 2) + r.choice(['- ', '1. ', '- [x] ']) + one_line(r, 12) for _ in range(r.randint(1, 6))))
        elif k == 2: s.append('```\n' + '\n'.join(r.choice(['', '\tint x;', 'y' * r.randint(1, 200), '日本' * 50]) for _ in range(r.randint(0, 6))) + '\n```')
        elif k == 3:
            n = r.randint(1, 6); s.append('\n'.join('|' + '|'.join(one_line(r, 6) if i != 1 else r.choice(['---', ':-:', '--:']) for _ in range(n)) + '|' for i in range(r.randint(2, 6))))
        elif k == 4: s.append('> ' + words(r, 20).replace('\n', '\n> '))
        elif k == 5: s.append('![p](p%d.png)' % r.randrange(3))
        elif k == 11: s.append(chart(r))
        elif k == 6: s.append(r.choice(['---', '<!-- x\ny -->', '<p>html <b>x</b> <img src="p1.png"></p>', '> - ![q](p2.png)\n>\n> 1. x']))
        else: s.append(words(r, 60))
    return '\n\n'.join(s) + '\n'

KEYS = ['j'] * 6 + ['k'] * 4 + [' ', 'b', 'd', 'u', 'g', 'G', '\t', '\t', '\t', '\x1b[Z', '\r', '\r', '\x7f', '\x7f', 't', 'h', 'n', 'N', 'r', '\x1b[B', '\x1b[A', '\x1b[6~', '\x1b[5~', '\x1b[H', '\x1b[F', 'size', 'find', 'bar', 'bar', 'bar', 'wheel', 'wheel', 'click', 'click', 'drag', 'drag', 'drag', 'esc']
def bar(mdv):
    """スクロールバー: つまみの場所、ドラッグ、外を押す、押し続ける、ホイール"""
    with tempfile.TemporaryDirectory() as d:
        open(f'{d}/a.md', 'w').write('```\n' + '\n'.join(f'line {i}' for i in range(400)) + '\n```\n')
        run = screen.Run([mdv, f'{d}/a.md'], 60, 21); first = lambda: int(run.t.lines()[0].split()[1])
        try:
            run.start(); assert run.t.mouse and run.thumb() == [0] and [r[-1][0] for r in run.t.cell[:20]] == [' '] + ['|'] * 19, '形'
            run.mouse(65, 5, 5); assert first() == 3, 'ホイール'
            run.mouse(64, 5, 5); run.mouse(64, 5, 5); assert first() == 0, 'ホイールで上の端'
            run.mouse(0, 59, 10); run.mouse(0, 59, 10, up=True); assert first() == 19, '外を押す'
            run.mouse(0, 5, 10); run.mouse(32, 5, 15); run.mouse(0, 5, 15, up=True); assert first() == 19, '本文を押しても動かない'
            run.key('g'); run.mouse(0, 59, 0); assert first() == 0, 'つかんだだけでは動かない'
            for y in (3, 9, 14, 19, 7): run.mouse(32, 59, y); assert run.thumb() == [y], 'つまみがマウスからずれる'
            run.mouse(32, 30, 25); assert run.thumb() == [19] and 'line 399' in run.t.lines()[19], '下の端'
            run.mouse(0, 30, 25, up=True); run.key('g'); run.mouse(0, 59, 12); end = time.time() + 5
            while run.thumb()[0] < 12 and time.time() < end: n = run.t.frames; run.pump(lambda: run.t.frames > n)
            at = first(); assert run.thumb() == [12], '押し続ける'
            run.mouse(0, 59, 12, up=True); time.sleep(.2); run.key('j'); assert first() == at + 1, '離したら止まる'
            os.write(run.fd, b'/li'); run.t.frames = 0; os.write(run.fd, b'\x1b[<65;5;5M'); os.write(run.fd, b'ne 7\r'); run.pump(lambda: run.t.frames > 0)
            assert run.quit() == 0 and not run.t.mouse, '終わり方'
        except AssertionError as e: return str(e) or 'assert'
        finally: run.kill()
def click(mdv):
    """リンクのクリック: 押して離すと開く、ずらして離すと開かない、折り返した続き・全角の右半分でも開く"""
    with tempfile.TemporaryDirectory() as d:
        open(f'{d}/a.md', 'w').write('前の文 [日本語](b.md) 後\n\n[' + 'とても長いリンク' * 8 + '](b.md)\n\n[下](#下の見出し)\n' + '\n本文\n' * 40 + '\n## 下の見出し\n' + '\n本文\n' * 40)
        open(f'{d}/b.md', 'w').write('# 二つ目\n\n[C](c.c)\n'); open(f'{d}/c.c', 'w').write('int main(void) { return 0; } // *a*\n')
        run = screen.Run([mdv, f'{d}/a.md'], 40, 20); text = lambda y: ''.join(c for c, _ in run.t.cell[y][:-1]).strip(); line = lambda: text(0)     # 右端はスクロールバー
        def tap(x, y, x2=None): run.mouse(0, x, y); run.mouse(0, x if x2 is None else x2, y, up=True)
        try:
            run.start(); here = line()
            for x in (7, 14): tap(x, 0); assert line() == here, 'リンクの外で開いた'
            tap(8, 0, 20); assert line() == here and 'Enter: b.md' in run.t.lines()[-1], 'ずらして離した'
            for x, y in ((8, 0), (13, 0), (3, 3)): tap(x, y); assert line() == '二つ目', ('開かない', x, y); run.key('\x7f'); assert line() == here, '戻らない'
            tap(8, 0); tap(1, [text(i) for i in range(19)].index('C')); assert line() == 'int main(void) { return 0; } // *a*', 'C のソース'; run.key('\x7f'); run.key('\x7f'); assert line() == here, '戻らない'
            y = [text(i) for i in range(19)].index('下'); tap(1, y); assert line() == '下の見出し', '同じ文書の中'
            run.key('g'); run.key('\x7f'); run.resize(80, 20); here = line(); assert 'Back' not in run.t.lines()[-1], '戻る所がないのに'
            tap(3, 19); assert line() == here
            tap(8, 0); tap(3, 19, 30); assert line() == '二つ目', 'ずらして離した'
            tap(3, 19); assert line() == here and 'Back' not in run.t.lines()[-1], '戻るボタン'
            at = run.t.lines()[-1].index
            tap(at('contents'), 19); assert line() == 'Contents'; tap(8, 19); assert line() == here, '目次'
            tap(at('h:help'), 19); assert line() == 'mdv'; tap(1, 19); assert line() == here, '説明'
            run.mouse(0, at('/:sea'), 19); os.write(run.fd, b'\x1b[<0;%d;20m' % (at('/:sea') + 1)); time.sleep(.2); os.write(run.fd, '見出し'.encode()); run.key('\r')
            assert line() == '下の見出し' and '/見出し   n:next' in run.t.lines()[-1], '検索'
            run.key('g')
            q = at('q:quit'); run.mouse(0, q, 19); os.write(run.fd, b'\x1b[<0;%d;20m' % (q + 1)); run.pump(lambda: False); assert run.code == 0 and not run.t.mouse, '終わる'
        except AssertionError as e: return str(e) or 'assert'
        finally: run.kill()
def copy(mdv):
    """なぞってコピー: 折り返す前の文に戻る、飾りは入らない、コードはタブも元のまま、画面の端で送る、どの幅でも同じ"""
    long = 'これは折り返す長い文章です。' * 9; eng = ' '.join('word%d' % i for i in range(60)); code = 'int main(void)\n{\n\treturn 0;\n\n\t\t// ' + 'x' * 150 + '\n}'
    text = f'# 題\n\n{long}\n\n### 小さい題\n\n{eng}\n\n- 一つ目 [リンク](b.md)\n- {long}\n  - 中\n\n> 引用 {eng}\n\n| a | b |\n|---|---|\n| 1 | 二 |\n\n- x\n\n```\n' + code + '\n```\n\n終わり\n'
    want = None
    with tempfile.TemporaryDirectory() as d:
        open(f'{d}/a.md', 'w').write(text); open(f'{d}/b.md', 'w').write('# 二つ目\n')
        for raw, plain in (('```\nall:\n\tcc\n  \tx\n\t  y\tz\n```', 'all:\n\tcc\n  \tx\n\t  y\tz'), ('- a\n\n  ```\n  p\n  \t\tq\n  ```', 'p\n\t\tq'), ('> ```\n> p\n> \t\tq\n> ```', None), ('\ti\n\t\tj\n\n\tk', 'i\n\tj\n\nk')):
            open(f'{d}/c.md', 'w').write(raw + '\n'); run = screen.Run([mdv, f'{d}/c.md'], 50, 12)
            try:
                run.start(); y = next(y for y, r in enumerate(run.t.cell) if r[4][1][1] is not None and any(c.strip() for c, _ in r[:-1]))
                for _ in range(2): run.mouse(0, 6, y); run.mouse(0, 6, y, up=True)
                assert plain is None or run.t.copied == [plain], ('タブ', raw, run.t.copied)
                assert run.quit() == 0
            except AssertionError as e: return repr(e)
            finally: run.kill()
        for cols in (40, 73, 120):
            run = screen.Run([mdv, f'{d}/a.md'], cols, 16); text_at = lambda w: next((l.index(w), y) for y, l in enumerate(run.t.lines()[:-1]) if w in l)
            def drag(x, y, x2, y2): run.mouse(0, x, y); run.mouse(32, x2, y2); run.mouse(0, x2, y2, up=True); return run.t.copied[-1]
            try:
                run.start(); assert drag(0, 0, cols - 2, 3).startswith('題\n\nこれは'), ('題', run.t.copied, run.t.lines()[:4])
                assert 'Copied' in run.t.lines()[-1] and any(7 in c[1][2] for c in run.t.cell[0][:-1]), '知らせ・反転'
                run.key('\x1b'); assert not any(7 in c[1][2] for q in run.t.cell[:-1] for c in q[:-1]), 'Esc で消える'
                n = len(run.t.copied); run.mouse(0, 0, 0); run.mouse(32, cols - 2, 15); end = time.time() + 30       # いちばん下の行で待つと、終わりまで送る
                while '終わり' not in run.t.lines()[14] and time.time() < end: f = run.t.frames; run.pump(lambda: run.t.frames > f)
                run.mouse(0, cols - 2, 15, up=True); run.pump(lambda: len(run.t.copied) > n); run.key('\x0c'); all_ = run.t.copied[-1]; assert len(run.t.copied) == n + 1
                good = f'題\n\n{long}\n\n小さい題\n\n{eng}\n\n• 一つ目 リンク\n• {long}\n  - 中\n\n引用 {eng}\n\na\tb\n1\t二\n\n• x\n\n{code}\n\n終わり'
                assert all_ == good, ('全部', cols, [p for p in zip(all_.split('\n'), good.split('\n')) if p[0] != p[1]][:2])
                run.key('G'); x, y = text_at('return'); run.mouse(0, x, y); run.mouse(0, x, y, up=True); run.mouse(0, x, y); run.mouse(0, x, y, up=True); assert run.t.copied[-1] == code, ('コード', cols, run.t.copied[-1])
                run.mouse(0, 0, 10); run.mouse(32, 0, 0); end = time.time() + 30                                    # いちばん上の行で待つと、頭まで戻る
                while run.t.lines()[0].strip() != '題' and time.time() < end: f = run.t.frames; run.pump(lambda: run.t.frames > f)
                n = len(run.t.copied); run.mouse(0, 0, 0, up=True); run.pump(lambda: len(run.t.copied) > n); run.key('\x0c'); assert good.startswith(run.t.copied[-1][:400]) and len(run.t.copied[-1]) > 400, ('上へ', cols, run.thumb(), run.t.copied[-1])
                run.key('g'); run.key(' '); x, y = text_at('リンク') if any('リンク' in l for l in run.t.lines()[:-1]) else (None, None)
                n = len(run.t.copied)
                if x is not None:
                    x = sum(2 if screen.unicodedata.east_asian_width(c) in 'WF' else 1 for c in run.t.lines()[y][:x])
                    run.mouse(0, x, y); run.mouse(32, x + 4, y); run.mouse(0, x + 4, y, up=True); assert run.t.copied[n:] == ['リンク'], ('リンクの文字', run.t.copied[n:])
                    run.mouse(0, x, y); run.mouse(32, x + 1, y); run.mouse(0, x + 1, y, up=True); assert run.t.lines()[0].strip() == '二つ目' and len(run.t.copied) == n + 1, '手のぶれ'
                assert run.quit() == 0
            except (AssertionError, StopIteration) as e: return repr(e)
            finally: run.kill()
def esc(mdv):
    """Esc: 選択を消す → 前の文書へ → 終わる。目次・説明はすぐ閉じる。途切れて届いた矢印、続けて押した Esc"""
    with tempfile.TemporaryDirectory() as d:
        open(f'{d}/a.md', 'w').write('# 一つ目\n\n[次](b.md)\n' + '\n本文\n' * 40); open(f'{d}/b.md', 'w').write('# 二つ目\n\n本文\n')
        run = screen.Run([mdv, f'{d}/a.md'], 60, 12); first = lambda: run.t.lines()[0].strip(); sel = lambda: 'Enter: ' in run.t.lines()[-1]
        try:
            run.start()
            for k, name in (('t', 'Contents'), ('h', 'mdv')): run.key(k); assert first() == name; run.key('\x1b'); assert first() == '一つ目', k
            run.key('\t'); assert sel(); run.key('\x1b'); assert not sel() and first() == '一つ目', 'リンクの選択'
            run.key('\t'); run.key('\r'); assert first() == '二つ目'
            run.mouse(0, 1, 0); run.mouse(32, 5, 0); run.mouse(0, 5, 0, up=True); run.key('\x1b'); assert first() == '二つ目', '文字の選択'
            run.key('\x1b'); assert first() == '一つ目', '戻る'
            os.write(run.fd, b'\x1b'); time.sleep(.1); run.key('[B'); assert first() != '一つ目' and run.code is None, '途切れた矢印'
            run.key('g'); run.key('h'); os.write(run.fd, b'\x1b\x1b\x1b'); run.pump(lambda: False); assert run.code == 0 and not run.t.mouse and not run.t.alt, '続けて押して終わる'
        except AssertionError as e: return repr(e)
        finally: run.kill()
def one(mdv, seed):
    r = random.Random(seed); log = []
    with tempfile.TemporaryDirectory() as d:
        for i in range(3): png(f'{d}/p{i}.png', r)
        for f in 'ab': open(f'{d}/{f}.md', 'w').write(document(r))
        run = screen.Run([mdv, f'{d}/a.md'], r.randint(20, 140), r.randint(4, 45), sixel=r.random() < .7, back=r.choice([0x0c0c0c, 0xfcfcfc, None]))
        try:
            run.start(); assert run.t.alt and not run.t.cursor
            for _ in range(60):
                k = r.choice(KEYS); log.append(k)
                if k == 'size': run.resize(run.t.cols + r.choice([-1, 1]) if r.random() < .2 and 30 < run.t.cols < 130 else (run.t.cols + r.randint(1, 60)) % 121 + 20, r.randint(4, 45))
                elif k == 'find': os.write(run.fd, r.choice('/?').encode() + r.choice(['日本', 'HELLO', 'hello', 'x', '章 word', 'zz', '']).encode()); run.key('\r')
                elif k == 'wheel': run.mouse(r.choice([64, 65]), 3, 1)
                elif k == 'click':
                    x, y = r.randrange(run.t.cols - 1), r.randrange(run.t.rows)
                    bottom = run.t.lines()[-1]
                    if y == run.t.rows - 1 and any(0 <= bottom.find(w) <= x < bottom.find(w) + len(w) for w in ('q:quit', '/:search')): x = 3      # 終わる・入力を待つ
                    on = [(i, j) for j, q in enumerate(run.t.cell[:-1]) for i, c in enumerate(q[:-1]) if 4 in c[1][2]]
                    if on: x, y = r.choice(on)
                    run.mouse(0, x, y); run.mouse(0, x, y, up=True)
                elif k == 'esc':                # 戻る所がなければ終わるので、先に説明を開く
                    run.key('h'); run.key('\x1b')
                elif k == 'drag':
                    at = lambda: (r.randrange(run.t.cols - 1), r.randrange(run.t.rows - 1)); x, y = at(); run.mouse(0, x, y)
                    for _ in range(r.randint(1, 4)): x, y = at(); run.mouse(32, x, max(y, 1))         # いちばん上の行では、時間で送る（画面を比べられない）
                    if r.random() < .8: run.mouse(0, x, max(y, 1), up=True)
                elif k == 'bar':
                    b = run.thumb(); assert b == list(range(b[0], b[-1] + 1)), 'つまみが切れている'
                    run.mouse(0, run.t.cols - 1, r.randrange(run.t.rows - 1))
                    for _ in range(r.randrange(3)): run.mouse(32, run.t.cols - 1, r.randrange(run.t.rows))
                    run.mouse(0, run.t.cols - 1, 0, up=True)
                else: run.key(k)
                a = (run.t.lines()[:-1], [[c for c in q] for q in run.t.cell[:-1]], run.t.img.copy())
                run.key('\x0c'); b = (run.t.lines()[:-1], run.t.cell[:-1], run.t.img)
                assert a[0] == b[0], ('文字が違う', [p for p in zip(a[0], b[0]) if p[0] != p[1]][:3])
                assert a[1] == b[1], '色が違う'
                assert np.array_equal(a[2], b[2]), '絵が違う'
            assert run.quit() == 0 and not run.t.alt and run.t.cursor, '終わり方'
        except AssertionError as e: return seed, str(e) or 'assert', log, run.t.lines()
        finally: run.kill()
    return seed, None, log, None

if __name__ == '__main__':
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 40; first = int(sys.argv[3]) if len(sys.argv) > 3 else 1; e = bar(sys.argv[1]); c = click(sys.argv[1]); g = shapes(sys.argv[1]); p = copy(sys.argv[1]); q = esc(sys.argv[1]); bad = sum(x is not None for x in (e, c, g, p, q))
    print(f'NG: グラフの形: {g}' if g else 'ok: グラフの形')
    print(f'NG: リンクのクリック: {c}' if c else 'ok: リンクのクリック')
    print(f'NG: Esc: {q}' if q else 'ok: Esc')
    print(f'NG: なぞってコピー: {p}' if p else 'ok: なぞってコピー')
    print(f'NG: スクロールバー: {e}' if e else 'ok: スクロールバー')
    with cf.ProcessPoolExecutor(4) as ex:
        for seed, e, log, lines in ex.map(one, [sys.argv[1]] * n, range(first, first + n)):
            if e:
                bad += 1
                if bad <= 2: print('NG: 種', seed, e, log[-6:]); print('\n'.join(lines or []))
    print(f'ok: mdv の画面 {n} 通り' if not bad else f'NG: {bad} / {n}'); sys.exit(bad > 0)
