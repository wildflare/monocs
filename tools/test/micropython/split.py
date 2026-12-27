# 流す試験を集めて分ける: split.py SRC OUT PARTS [NAME...]。OUT/t に試験の写しと list.0〜（1 行に フォルダ・ファイル・オプション）
import os, re, shutil, subprocess, sys

src, out, parts, names = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4:]
tests, t = os.path.join(src, "tests"), os.path.join(out, "t")
DIRS = ("basics", "cmdline", "extmod", "float", "import", "io", "micropython", "misc", "stress", "thread", "unicode", "ports/unix")
# 比べられないもの: 番地・スタックの量を出すもの、今いるフォルダを消すもの（FAT ではできない）
SKIP = set(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "skip.txt")).read().split("\n"))
os.makedirs(t)
files = []
for d in DIRS:
    shutil.copytree(os.path.join(tests, d), os.path.join(t, d), ignore=shutil.ignore_patterns("*.exp", "*.mpy.*", "__pycache__"))
    for f in sorted(os.listdir(os.path.join(tests, d))):
        n = d + "/" + f
        if not f.endswith(".py") or f.startswith("repl_") or n in SKIP or (names and not any(x in n for x in names)):
            continue
        opts = "-X emit=bytecode"
        if d == "cmdline":
            m = re.match(r"# cmdline: *(.*)", open(os.path.join(tests, n)).readline())
            opts = m.group(1) if m else ""
        files.append("%s %s %s" % (d, f, opts))
shutil.copytree(os.path.join(src, "lib/micropython-lib/python-stdlib/unittest"), os.path.join(t, "unittest"))
shutil.copytree(os.path.join(src, "extmod/asyncio"), os.path.join(t, "extmod_lib", "asyncio"))
for i in range(parts):
    if files[i::parts]:
        with open(os.path.join(t, "list.%d" % i), "w") as f:
            f.write("".join("t " + x + "\n" for x in files[i::parts]))
