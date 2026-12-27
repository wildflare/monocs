# run.sh が使う: perf wait の表を読み、waits.c の待ちが正しい場所・長さで出ているか
import re, sys
text = sys.stdin.read(); bad = 0
slack = 1 if sys.argv[1:] == ["hw"] else 2        # QEMU は、混んでいると眠りが延びる
rows = [(float(m[1]), int(m[2]), float(m[3]), m[4] or "", m[5]) for m in
        re.finditer(r"^ +([\d.]+) +[\d.]+% +(\d+) +[\d.]+ +([\d.]+) +(\d+%)?!? +(\S.*)$", text, re.M)]
late = {m[1] for m in re.finditer(r"\d+%! +(\S.*)$", text, re.M)}
def find(*words): return [r for r in rows if all(w in r[4] for w in words)]
def check(name, ok, got):
    global bad
    bad += not ok
    print(("ok    " if ok else "NG    ") + name, "" if ok else got)
def total(name, lo, hi, *words, times=None):
    r = find(*words); t = sum(x[0] for x in r); n = sum(x[1] for x in r)
    hi *= slack; check(name, lo <= t <= hi and (times is None or times[0] <= n <= times[1]), (t, n, r))
total("nanosleep 60ms x 5", 285, 330, "nanosleep <- long_naps (waits.c:")
total("usleep 2ms x 100", 185, 260, "usleep <- short_naps (waits.c:", times=(95, 160))
total("a thread's nanosleep 13ms x 20", 245, 300, "nanosleep <- writer (waits.c:")
total("read from a pipe written every 13ms", 235, 300, "read", "<- wait_pipe (waits.c:", times=(18, 30))
check("the pipe wait does not end at the 10ms timer", not [w for w in late if "wait_pipe" in w], late)
total("waiting for the malloc lock", 0.5, 1e9, "[lock malloc]", "churn (waits.c:")
total("writing to the SD card", 1, 1e9, "[SD card write]", "write_file (waits.c:")
check("the program ran", "waits: done" in text, text[-500:])
check("a program that does not wait", re.search(r"perf wait: 0\.\d+ s while", text), text[-300:])
sys.exit(bad != 0)
