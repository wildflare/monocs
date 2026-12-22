#!/bin/sh
# カーネル用のヒープが、同じことの繰り返しで増え続けないか（QEMU。2026-12-22）
#   sh tools/test/leak/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
# アプリのヒープはアプリの終わりに丸ごと捨てるので、残りうるのはカーネル用のヒープだけ。leak.sh の操作ごとに、
# 3 回暖めてから 10 回繰り返し、増えた量（ファイルのキャッシュを除く）が LIMIT バイト（既定 1000）を超えたら失敗
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
D=$R/tools/test/leak
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mkdir -p "$T/fold"
printf '#include <stdio.h>\nint main(void) { puts("ok"); return 0; }\n' > "$T/ok.c"
printf '#include "nohead.h"\nint main(void) { return x; }\n' > "$T/bad.c"
printf 'int f(void);\nint main(void) { return f(); }\n' > "$T/fold/a.c"
printf 'int f(void) { return 0; }\n' > "$T/fold/b.c"
printf 'fold: a.o b.o\n\t$(CC) -o $@ $^\n' > "$T/fold/Makefile"
printf '#include <stdlib.h>\nstatic char *p;\nint service_start(int c, char **v) { p = malloc(5000); return p == 0; }\nint service_poll(void) { return 0; }\nvoid service_stop(void) { free(p); }\n' > "$T/ok_svc.c"
mmd -i "$P" ::/root/test ::/root/test/fold 2>/dev/null || true
mcopy -i "$P" "$T/fold/a.c" "$T/fold/b.c" "$T/fold/Makefile" ::/root/test/fold/
mcopy -i "$P" "$D/kheap.c" "$D/killed.c" "$D/leak.sh" "$T/ok.c" "$T/bad.c" "$T/ok_svc.c" "$R/samples/http_get.c" "$R/tools/test/linuxapi.c" \
    "$R/tools/test/epoll/eptest.c" "$R/tools/test/unix/untest.c" "$R/tools/test/sockpair/sptest.c" \
    "$R/tools/test/dup/duptest.c" "$R/tools/test/pthread/pthtest.c" "$R/tools/test/openmp/omptest.c" ::/root/test/
# 3 つに分けて同時に流す（1 つ 2〜3 分）
part() {
    cp "$T/sd.img" "$T/sd$1.img"
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd$1.img" 40 160 'until:/> :120' \
        "keys:cd /root/test; for p in $2; do cc -o \$p \$p.c; done; cc -fopenmp -o omptest omptest.c; echo cc\"\"-ok\\r" 'until:cc-ok:300' \
        "keys:sh leak.sh $1 > out.txt; echo leak\"\"-ok\\r" 'until:leak-ok:600' screen 'keys:sync; echo sync""-ok\r' 'until:sync-ok:60' > "$T/log$1" 2>&1 || true
    mcopy -n -i "$T/sd$1.img@@1048576" ::/root/test/out.txt "$T/out$1.txt" 2>/dev/null || { echo "NG: $1 の結果がない"; }
}
part 1 "kheap killed" & part 2 "kheap killed" & part 3 "kheap linuxapi eptest untest sptest duptest pthtest" & wait
[ -n "$KEEP" ] && cat "$T"/log? > "$KEEP"
cat "$T"/out?.txt | awk -v lim=${LIMIT:-1000} '$1 in a { d = $2 - a[$1]; n++; bad = d > lim; if (bad) f = 1; printf "%s: %-9s %+d bytes / 10\n", bad ? "NG" : "ok", $1, d; next } { a[$1] = $2 }
    END { if (n != 23) { print "NG: " n " 個しか終わっていない"; f = 1 } exit f }'
