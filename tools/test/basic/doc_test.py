#!/usr/bin/env python3
# BASIC のリファレンス（docs/manual/basic-reference.md と英語版）の例を動かして、書いてある出力と比べる
#   python3 doc_test.py BASIC           Linux で（BASIC は作ったコマンド）
#   python3 doc_test.py hw              実機で（NOS_HOST）
#   python3 doc_test.py BASIC --update  出力の囲みとキーワードの索引を書き直す（中身は読んで確かめること）
# 例の書き方: ```basic の囲みがプログラムで、すぐ後の ```text の囲みが出力（行の終わりの空白は見ない）。
#   前の行に <!-- input: 文 -->: キーボードから打つ行。<!-- run only -->: エラーなしで終わることだけを見る（乱数・時刻・
#   画面の操作）。<!-- no run -->: 動かさない（GPIO・終わらないもの）
# ほかに見るもの: token.c のキーワードがすべて見出しにある、exec.c のエラーの文と番号がすべて表にある、日本語版と英語版の例が同じ
import os, re, subprocess, sys, tempfile
R = os.path.abspath(os.path.dirname(__file__) + "/../../..")
DOCS = {"ja": R + "/docs/manual/basic-reference.md", "en": R + "/docs/en/manual/basic-reference.md"}
BLOCK = re.compile(r"((?:<!-- (?:input: [^\n]*|no run|run only) -->\n)*)```basic\n(.*?)```\n(?:\n```text\n(.*?)```\n)?", re.S)
bad = 0

def ng(*a):
    global bad
    bad += 1
    print("NG:", *a)

def examples(text):
    for m in BLOCK.finditer(text):
        yield m, re.findall(r"input: (.*) -->", m[1]), "no run" in m[1], m[2], m[3], "run only" in m[1]

def tidy(s):
    s = re.sub(r"\033\[[0-9;?]*[A-Za-z]", "", s)     # 画面を消すなど
    return "\n".join(l.rstrip() for l in s.replace("\r", "").split("\n")).rstrip()

def run_all(cmd, progs):            # progs: [(打つ行, プログラム)] → 出力の並び
    with tempfile.TemporaryDirectory() as d:
        os.mkdir(d + "/ex")
        for i, (keys, prog) in enumerate(progs):
            open(f"{d}/ex/{i}.bas", "w").write(prog)
            open(f"{d}/ex/{i}.in", "w").write("".join(k + "\n" for k in keys))
        open(d + "/ex/run.sh", "w").write(
            'export BASIC_GRAPHICS=none TZ=JST-9\ncd "$1"\nmkdir -p w; cd w\ni=0\nwhile [ $i -lt %d ]; do\n'
            'echo "=== $i"; timeout 10 "$2" ../$i.bas < ../$i.in 2>&1; echo "=== rc $?"; i=$((i+1)); done\n' % len(progs))
        nos = ["python3", R + "/tools/uart/nos.py"]
        if cmd == "hw":
            subprocess.run(nos + ["cmd", " rm -rf /tmp/basicdoc"], capture_output=True)
            subprocess.run(nos + ["pushdir", d + "/ex", "/tmp/basicdoc"], check=True, capture_output=True)
            out = subprocess.run(nos + ["cmd", " sh /tmp/basicdoc/run.sh /tmp/basicdoc basic"], capture_output=True).stdout
        else:
            out = subprocess.run(["sh", d + "/ex/run.sh", d + "/ex", os.path.abspath(cmd)], capture_output=True).stdout
    out = out.decode().replace("\r", "")
    return re.findall(r"^=== \d+\n(.*?)=== rc (\d+)$", out, re.S | re.M)

def anchors(heads):                 # GitHub の付け方（同じ名前の 2 つ目からは -1、-2）
    seen, out = {}, {}
    for h in heads:
        a = re.sub(r"[^\w -]", "", h.lower()).replace(" ", "-")
        n = seen[a] = seen.get(a, -1) + 1
        out[h] = f"{a}-{n}" if n else a
    return out

def main():
    cmd, update = sys.argv[1], "--update" in sys.argv
    src = open(R + "/bin/basic/token.c").read()
    words = re.findall(r'\{"([A-Z]+\$?)",', src[:src.index("find_word")])
    src = open(R + "/bin/basic/exec.c").read()
    names = dict(re.findall(r'\[(E_\w+)\] = "([^"]+)"', src))
    enum = re.search(r"\bE_NEXT = 1.*?\}", open(R + "/bin/basic/basic.h").read(), re.S)[0]
    code, codes = 0, {}
    for n, v in re.findall(r"(E_\w+)(?: = (\d+))?", enum):
        code = int(v) if v else code + 1
        codes[n] = code
    texts = {k: open(p).read() for k, p in DOCS.items() if os.path.exists(p)}
    progs = {}
    for lang, text in texts.items():
        link = anchors(re.findall(r"^#+ (.+)$", re.sub(r"```.*?```", "", text, flags=re.S), re.M))
        heads = re.findall(r"^### (.+)$", text, re.M)
        where = {w: h for h in reversed(heads) for w in re.split(r"[ ,]+", h)}
        where.update({h: h for h in heads})
        for a in re.findall(r"\]\(#([^)]+)\)", text):
            if a not in link.values():
                ng(lang, "行き先のないリンク", a)
        for w in words:
            if w not in where:
                ng(lang, "見出しにないキーワード", w)
        for n, msg in names.items():
            if not re.search(rf"^\| {codes[n]} \| `{re.escape(msg)}` \|", text, re.M):
                ng(lang, "表にないエラー", codes[n], msg)
        index = " ".join(f"[{w}](#{link[where[w]]})" for w in sorted(words) if w in where)
        new = re.sub(r"(<!-- index -->\n).*?(<!-- /index -->)", lambda m: m[1] + index + "\n" + m[2], text, flags=re.S)
        if new != text and not update:
            ng(lang, "索引が古い（--update で直す）")
        text = texts[lang] = new
        ex = [e for e in examples(text)]
        progs[lang] = [e[3] for e in ex]
        live = [e for e in ex if not e[2]]
        got = run_all(cmd, [(e[1], e[3]) for e in live])
        if len(got) != len(live):
            ng(lang, "動いた例の数", len(got), "/", len(live))
        parts, last = [], 0
        for (m, keys, _, prog, want, quiet), (out, rc) in zip(live, got):
            if quiet:
                if rc != "0":
                    ng(lang, "エラーで終わる例:\n" + prog + out)
                continue
            shown = want or ""
            for k in keys:              # 打った文字は、ここでは出ない（端末が出すもの）
                shown = shown.replace(k + "\n", "", 1)
            if update:
                typed = list(keys)
                out = re.sub(r"(\? |> )", lambda q: q[0] + (typed.pop(0) + "\n" if typed else ""), out) if keys else out
                parts += [text[last:m.start(1)] + m[1] + "```basic\n" + prog + "```\n\n```text\n" + tidy(out) + "\n```\n"]
                last = m.end(0)
            elif tidy(out) != tidy(shown):
                ng(lang, "出力が違う:\n" + prog + "--- 文書\n" + tidy(shown) + "\n--- 今\n" + tidy(out))
        if update:
            open(DOCS[lang], "w").write("".join(parts) + text[last:])
        print(f"{'NG' if bad else 'ok'}: basic の文書 {lang}: 例 {len(live)}（動かさないもの {len(ex) - len(live)}）")
    if len(progs) == 2 and progs["ja"] != progs["en"]:
        ng("日本語版と英語版の例が違う")
    sys.exit(bad > 0)

main()
