# linux.* と monocs.* を試験ごとに比べる: compare.py DIR
import glob, re, sys

def load(prefix):
    r, name = {}, None
    for p in sorted(glob.glob(sys.argv[1] + "/" + prefix + ".*")):
        for line in open(p, errors="replace").read().split("\n"):
            m = re.match(r"=== (\S+)$", line)
            if m:
                name = m.group(1); r[name] = []
            elif name:
                # 番地と、試験を置いたフォルダは環境で違う
                line = re.sub(r"(?<=[ @])(0x)?[0-9a-f]{8,12}(?=[ ,>])", "ADDR", line)
                if name.startswith("cmdline/"):     # バイトコードの一覧に出る番地と、使ったスタックの量
                    line = re.sub(r"(?<=[ @])[0-9a-f]{7,12}\b", "ADDR", line)
                    line = re.sub(r"(?<=_OBJ )[0-9a-f]+(?==)", "ADDR", line)    # 名前の番号（モジュールの数で変わる）
                    if re.match(r"(mem|stack|GC): | No. of ", line):
                        continue
                if name == "extmod/tls_threads.py" and re.match(r"(test_|start|done| ?ok|[0-9 ]*$)", line):
                    continue                        # 2 本のスレッドの表示が混ざる順は決まらない（結果の OK は残る）
                r[name].append(re.sub(r"\S*/t/(?=[a-z]+/)", "", line))
    return r

a, b = load("linux"), load("monocs")
for n in ["extmod/machine_timer.py"]:       # Linux 版の machine にはない。自分で確かめる試験なので、結果の OK を見る
    if n in b and any(re.match(r"OK( |$)", l) for l in b[n]):
        b[n] = a.get(n)
same = [n for n in a if a[n] == b.get(n)]
ran = [n for n in a if a[n][:1] != ["SKIP"]]
print("ok: %d 個のうち %d 個が Linux と同じ（SKIP でないもの %d 個）" % (len(a), len(same), len(ran)))
for n in a:
    if n not in same:
        print("DIFF:", n)
        x, y = a[n], b.get(n, ["(動いていない)"])
        k = next((i for i in range(min(len(x), len(y))) if x[i] != y[i]), min(len(x), len(y)))
        print("  Linux : " + " | ".join(x[k:k + 3])[:200])
        print("  Monocs: " + " | ".join(y[k:k + 3])[:200])
sys.exit(len(same) != len(a) or not a)
