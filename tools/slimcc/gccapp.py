#!/usr/bin/env python3
"""プログラムのフォルダ全体を、GCC の出したコードと slimcc の出したコードの 2 つにして、同じ実機で比べる（2026-12-29）。
  NOS_HOST=… python3 tools/slimcc/gccapp.py DIR NAME [--slimcc cc/slimcc-monocs] [--only gcc|new] [--gcc-flags='-O2']
DIR の compile_flags.txt（-l 以外）で .c を 1 つずつアセンブリにし、C の __asm__ に包んで、実機の /tmp/NAME_gcc と /tmp/NAME_new に送る。
カーネルを入れ替えずに、直したコンパイラの出すコードを、実際のプログラムで測れる。動かすのは人の手で:
  nos.py cmd ' cd /tmp; perf -e cycles run NAME_gcc 引数; perf record -e cycles run NAME_new 引数'
GCC はベクトル化・表引きの switch（-fno-jump-tables）なし。Lua・jq・MicroPython・SQLite で使った（docs/slimcc-codegen.md の 54・55）"""
import argparse, concurrent.futures, fnmatch, os, re, shutil, subprocess, sys, tempfile

GCC = """-w -mcpu=cortex-a53 -fno-tree-vectorize -fno-tree-slp-vectorize -fno-pic -fno-pie -fno-jump-tables -fno-section-anchors
 -fno-ipa-icf -fno-stack-protector -fno-asynchronous-unwind-tables -mno-outline-atomics -nostdinc -D_POSIX_THREADS=1
 -D_POSIX_MONOTONIC_CLOCK=200112L -D_POSIX_PRIORITY_SCHEDULING=200809L -DFD_SETSIZE=1024 -D__MONOCS__=1
 -D__builtin_math_constant_nanf()=__builtin_nanf("") -D__builtin_math_constant_inff()=__builtin_inff()
 -D_SC_NPROCESSORS_CONF=1000 -D_SC_NPROCESSORS_ONLN=1001""".split()
LIMITS = """SCHAR_MAX SCHAR_MIN UCHAR_MAX SHRT_MAX SHRT_MIN USHRT_MAX INT_MAX INT_MIN UINT_MAX LONG_MAX LONG_MIN ULONG_MAX LLONG_MAX
 LLONG_MIN ULLONG_MAX CHAR_BIT""".split()
RULES = [(r"^\tb(eq|ne|lt|le|gt|ge|hi|ls|mi|pl|vs|vc)\t", r"\tb.\1\t"), (r"^\tbcc\t", "\tb.lo\t"), (r"^\tbcs\t", "\tb.hs\t"),
         (r"\tuxtw\tx([0-9]+), ", r"\tmov\tw\1, "), (r"^\t\.section\t\.rodata.*", "\t.section .rodata"),
         (r"^\t\.section\t\.text[^,]*,.*", "\t.text")]
DROP = re.compile(r"^\t\.(ident|cfi|arch|cpu)|^\t\.section\t\.note")

def limits(d):      # Monocs の limits.h は GCC では読めないので、数だけのもの
    src = "#include <limits.h>\n" + "\n".join(f'"{x}" {x}' for x in LIMITS)
    out = subprocess.run(["gcc", "-E", "-P", "-"], input=src, capture_output=True, text=True, check=True).stdout
    with open(d + "/limits.h", "w") as f:
        f.write("#pragma once\n#define CHAR_MIN 0\n#define CHAR_MAX 255\n#define PATH_MAX 1024\n#define SSIZE_MAX 9223372036854775807L\n")
        for name, v in re.findall(r'"(\w+)" (.*)', out):
            f.write(f"#define {name} ({v})\n")

def wrap(asm, gcc):
    asm = subprocess.run([sys.executable, "tools/slimcc/neon_words.py"], input=asm, capture_output=True, text=True, check=True).stdout
    out = []
    for l in asm.splitlines():
        if gcc:
            if DROP.search(l):
                continue
            for a, b in RULES:
                l = re.sub(a, b, l)
        out.append('"' + l.replace("\\", "\\\\").replace('"', '\\"') + '\\n"')
    return "__asm__(\n" + "\n".join(out or ['""']) + "\n);\n"

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir"); ap.add_argument("name"); ap.add_argument("--slimcc", default="cc/slimcc-monocs")
    ap.add_argument("--tag", default="new", help="slimcc 版の置き場所の名前（/tmp/NAME_TAG）")
    ap.add_argument("--only", choices=["gcc", "new"]); ap.add_argument("--gcc-flags", default="-O2")
    a = ap.parse_args()
    top, d = os.getcwd(), os.path.abspath(a.dir)
    lines = lambda f: [l.strip() for l in open(f) if l.strip() and l[0] != "#"] if os.path.exists(f) else []
    flags = lines(d + "/compile_flags.txt")
    libs = [f for f in flags if f.startswith("-l")]
    flags = [f for f in flags if not f.startswith("-l")]
    ign = [p.strip("/") for p in lines(d + "/.runignore")]
    skip = lambda r: any(fnmatch.fnmatch(r, p) or r.startswith(p + "/") or ("/" not in p and any(fnmatch.fnmatch(x, p) for x in r.split("/"))) for p in ign)
    srcs = sorted(r for b, _, fs in os.walk(d) for f in fs if f.endswith(".c") for r in [os.path.relpath(os.path.join(b, f), d)] if not skip(r))
    std = [f for f in flags if f.startswith("-std=")]
    kinds = [a.only] if a.only else ["gcc", "new"]
    with tempfile.TemporaryDirectory(dir=os.path.join(top, "build")) as t:
        os.mkdir(t + "/lim"); limits(t + "/lim")
        inc = [f"-I{top}/build/lib/{l[2:]}" for l in libs]
        def one(job):
            k, r = job
            if k == "gcc":
                cmd = ["gcc", *GCC, *a.gcc_flags.split(), *flags, "-isystem", t + "/lim", "-isystem", top + "/cc/slimcc_headers/include",
                       "-isystem", top + "/build/monocs-root/usr/include", *inc, "-S", "-o", "-", r]
                p = subprocess.run(cmd, cwd=d, capture_output=True, text=True)
                asm = p.stdout
            else:
                o = f"{t}/{r.replace('/', '__')}.s"
                p = subprocess.run([sys.executable, top + "/tools/port/monocs-cc", *flags, *libs, "-S", "-o", o, r], cwd=d, capture_output=True,
                                   text=True, env=dict(os.environ, MONOCS_SLIMCC=os.path.abspath(os.path.join(top, a.slimcc))))
                asm = open(o).read() if p.returncode == 0 else ""
            if p.returncode:
                err = [l for l in p.stderr.splitlines() if "error" in l] or [p.stderr.strip()]
                return f"{k} {r}: {err[0][-160:]}"
            with open(f"{t}/{k}/{r.replace('/', '__')}", "w") as f:
                f.write(wrap(asm, k == "gcc"))
        for k in kinds:
            os.mkdir(f"{t}/{k}")
            with open(f"{t}/{k}/compile_flags.txt", "w") as f:
                f.write("\n".join(std + libs) + "\n")
        with concurrent.futures.ThreadPoolExecutor(4) as ex:
            bad = [x for x in ex.map(one, [(k, r) for k in kinds for r in srcs]) if x]
        if bad:
            print("\n".join(bad[:10])); print(f"{len(bad)} 個が失敗"); sys.exit(1)
        for k in kinds:
            subprocess.run([sys.executable, "tools/uart/nos.py", "pushdir", f"{t}/{k}", f"/tmp/{a.name}_{k if k == 'gcc' else a.tag}"], check=True, stdout=subprocess.DEVNULL)
    print(f"{len(srcs)} ファイル → " + "、".join(f"/tmp/{a.name}_{k if k == 'gcc' else a.tag}" for k in kinds))

main()
