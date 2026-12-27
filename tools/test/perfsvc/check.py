# perfsvc/run.sh の出力を確かめる
import re, sys
hw = len(sys.argv) > 1 and sys.argv[1] == "hw"
text = sys.stdin.read()
bad = 0
def check(name, ok):
    global bad
    print(("ok: " if ok else "NG: ") + name)
    bad += not ok
def part(a, b):
    m = re.search(r"(?m)^%s$(.*?)^%s$" % (a, b), text, re.S)
    return m[1] if m else ""
def share(t, who, fn):
    m = re.search(r"([\d.]+)%\s+\d+\s+" + who + r"\s+" + fn + r"\b(.*)", t)
    return (float(m[1]), m[2]) if m else (0, "")
rec, plain, stat, last = part("A", "B"), part("B", "C"), part("C", "D"), part("D", "E")
if hw:      # QEMU は PMU の割り込みを真似ないので、関数ごとの記録（perf record）は実機だけ
    s, where = share(rec, "spin", "svc_burn")
    check("サービスの関数が、サービスの名前で出る（%.1f%%）" % s, s > 3 and " 3:" in where)
    a, where = share(rec, "app", "app_burn")
    check("アプリの関数も出る（%.1f%%）" % a, a > 10 and " 0:" in where)
    check("-s がなければ、サービスは出ない", share(plain, "app", "app_burn")[0] > 50 and "svc_burn" not in plain and "3:" not in plain)
m = re.search(r"core 3 \(services\): cycles ([\d,]+), inst ([\d,]+)", stat)
n = [int(x.replace(",", "")) for x in m.groups()] if m else [0, 0]
check("数えるだけの形にも、コア 3 の行（サイクル %d、命令 %d）" % tuple(n), n[0] > 0 and "services" not in plain)
if hw:
    # 1 回 30 万周 × 3〜5 命令が、1 秒に約 90 回。眠っている間は数えないので、サイクルはコア 1 つの 1 秒分（10 億）よりずっと少ない
    check("命令の数・サイクルが、サービスの仕事の量に合う", 50e6 < n[1] < 400e6 and n[0] < 700e6)
    check("眠るだけのコマンドでも、サービスが見える（続けて 6 回目）", share(last, "spin", "svc_burn")[0] > 3)
check("続けて何度も測れる", "BAD" not in text and "perf record: cycles" in last)
check("測った後も、サービスは動いている", re.search(r"spin", text[text.rfind("\nE\n"):]) is not None)
sys.exit(bad > 0)
