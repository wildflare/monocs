#!/usr/bin/env python3
# gcc の出したアセンブリのうち、v レジスタを使う命令を、GNU as で機械語にして .word に置き換える（内蔵アセンブラが
# 知らないベクトル命令があっても、gccbench.sh で測れるように。2026-12-23）。標準入力 → 標準出力。記号を使う命令はそのまま
import re
import subprocess
import sys
import tempfile

lines = sys.stdin.read().split("\n")
at = [i for i, l in enumerate(lines)
      if re.match(r"\t[a-z]", l) and re.search(r"[\t {,]v\d+(\.|\b)|\t(movi|mvni|ushr|sshr|shl|addp|fmaxnmp|faddp|fccmpe?|fmaxnm|fminnm|fmax|fmin|frint[a-z]|fcvt[anmp][su]|fcvtzs|fcvtzu|scvtf|ucvtf|extr|bfi|bfxil|bfc|ubfiz|sbfiz|sbfx|rev|clz|cls|rbit|smull|umull|smaddl|umaddl|smsubl|umsubl|smnegl|umnegl|mneg|fnmul|fabd|csetm)[\t ]|\t(add|sub|neg|abs)\td\d", l) and ":" not in l]
if at:
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(["as", "-march=armv8-a+crc", "-o", f"{d}/o", "-"], input="\n".join(lines[i] for i in at) + "\n", text=True, check=True)
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", f"{d}/o", f"{d}/b"], check=True)
        b = open(f"{d}/b", "rb").read()
    assert len(b) == 4 * len(at)
    for k, i in enumerate(at):
        lines[i] = "\t.word\t0x%08x" % int.from_bytes(b[4 * k:4 * k + 4], "little")
print("\n".join(lines), end="")
