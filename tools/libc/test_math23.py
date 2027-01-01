# test_math23.c が出した値（名前 型 x n 結果）を、mpmath の多倍長の値と比べる
import sys
from mpmath import mp, mpf, sin, cos, tan, asin, acos, atan, pi, expm1, log, log1p, sqrt, exp, frexp, ldexp, floor
mp.prec = 400
def hx(s):
    if s in ("nan", "-nan"): return None
    if s in ("inf", "-inf"): return mpf(s)
    neg = s.startswith("-"); s = s.lstrip("-")[2:]
    m, e = s.split("p"); a, _, b = m.partition(".")
    v = mpf(int(a + b, 16)) * mpf(2) ** (int(e) - 4 * len(b))
    return -v if neg else v
def red(x): return x - 2 * floor(x / 2)
def root(x, n):
    if n == 0 or (x < 0 and n % 2 == 0): return None
    if x == 0: return mpf(0) if n > 0 else mpf("inf")
    r = exp(log(abs(x)) / n)
    return -r if x < 0 else r
def powi(u, n):
    if u == 0: return mpf(1) if n == 0 else mpf(0) if n > 0 else mpf("inf")
    l = n * log(abs(u))
    if abs(l) > 20000: return mpf("inf") if l > 0 else mpf(0)
    r = exp(l)
    return -r if u < 0 and n % 2 else r
F = {"sinpi": lambda x: sin(pi * red(x)), "cospi": lambda x: cos(pi * red(x)),
     "tanpi": lambda x: mpf("inf") if red(x) in (mpf("0.5"), mpf("1.5")) else tan(pi * red(x)),
     "asinpi": lambda x: None if abs(x) > 1 else asin(x) / pi, "acospi": lambda x: None if abs(x) > 1 else acos(x) / pi, "atanpi": lambda x: atan(x) / pi,
     "exp2m1": lambda x: mpf("inf") if x > 20000 else expm1(x * log(2)), "exp10m1": lambda x: mpf("inf") if x > 20000 else expm1(x * log(10)),
     "log2p1": lambda x: None if x < -1 else -mpf("inf") if x == -1 else log1p(x) / log(2),
     "log10p1": lambda x: None if x < -1 else -mpf("inf") if x == -1 else log1p(x) / log(10),
     "rsqrt": lambda x: None if x < 0 else mpf("inf") if x == 0 else 1 / sqrt(x)}
P = {"f": (24, -125, 128), "d": (53, -1021, 1024), "l": (113, -16381, 16384)}
worst, bad = {}, 0
for line in sys.stdin:
    name, t, xs, ns, gs = line.split()
    x, g = hx(xs), hx(gs); n = int(ns); p, emin, emax = P[t]
    w = F[name](x) if name in F else powi(x, n) if name == "pown" else root(x, n) if name == "rootn" else None if x < -1 else powi(1 + x, n)
    if w is None or g is None:
        if (w is None) != (g is None): bad += 1; print("BAD", line.strip(), "want", w)
        continue
    if abs(w) >= mpf(2) ** emax * (1 - mpf(2) ** (-p - 1)): w = mpf("inf") * (1 if w > 0 else -1)
    if g == w or (abs(g) == abs(w) == mpf("inf")): continue
    if abs(w) == mpf("inf") or abs(g) == mpf("inf"):
        if min(abs(w), abs(g)) < mpf(2) ** emax * (1 - mpf(2) ** (3 - p)): bad += 1; print("BAD", line.strip(), "want", w)
        continue
    e = max(frexp(w)[1] if w else emin, emin)
    u = abs(g - w) / ldexp(mpf(1), e - p)
    if name in ("sinpi", "cospi", "tanpi") and abs(w) < mpf(2) ** -300: u = abs(g) * mpf(2) ** 200
    k = name + " " + t
    worst[k] = max(worst.get(k, 0), u)
    if u > 4:
        bad += 1
        if bad < 30: print("BAD", line.strip(), "want", mp.nstr(w, 40), "ulp", mp.nstr(u, 5))
print(", ".join(f"{k} {float(v):.2f}" for k, v in worst.items()), "(ulp)")
print("NG" if bad else "ok", "math23 mpmath", bad)
sys.exit(bad != 0)
