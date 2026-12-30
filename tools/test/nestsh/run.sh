#!/bin/sh
# 引数なしの sh（ほかのシェル・プログラムの中で開く対話のシェル）: exit・Ctrl-D で元に戻る、終了の値、変数と cd は戻る、
# Ctrl-C でシェルごと終わらない、履歴が消えない。いちばん外のシェルは exit で終わらない（2026-12-30）
#   sh tools/test/nestsh/run.sh [KERNEL]    （QEMU。先に make sdimage）
R=$(cd "$(dirname "$0")/../../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null
printf '#include <stdlib.h>\n#include <stdio.h>\nint main(void) { int r = system("sh"); printf("system %%d\\n", WEXITSTATUS(r)); }\n' > "$T/sys.c"
mcopy -i "$P" "$T/sys.c" ::/root/test/
timeout 200 python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 100 'until:/> :100' \
    'keys:cd /root/test; X=outer; o() { echo "$@" >> out.txt; }\r' 'wait:1' \
    'keys:sh\r' 'wait:3' 'keys:cd /; echo "in [$X] $(pwd)" >> /root/test/out.txt; X=inner\r' 'wait:2' 'keys:exit 5\r' 'wait:2' \
    'keys:o "out $? [$X] $(pwd)"\r' 'wait:2' \
    'keys:sh\r' 'wait:2' 'keys:(exit 4)\r' 'wait:1' 'keys:\x04' 'wait:2' 'keys:o "ctrl-d $?"\r' 'wait:1' \
    'keys:sh\r' 'wait:2' 'keys:while :; do :; done\r' 'wait:2' 'keys:\x03' 'wait:2' 'keys:echo "loop $?" >> out.txt\r' 'wait:1' \
    'keys:sleep 30\r' 'wait:3' 'keys:\x03' 'wait:2' 'keys:echo "app $?" >> out.txt\r' 'wait:1' \
    'keys:abc\x03' 'wait:1' 'keys:echo prompt >> out.txt; exit 6\r' 'wait:2' 'keys:o "still $?"\r' 'wait:1' \
    'keys:run sys.c >> out.txt\r' 'wait:6' 'keys:exit 7\r' 'wait:3' \
    'keys:run sys.c\r' 'wait:4' 'keys:echo "in system" >> out.txt; exit 8\r' 'wait:3' 'screen:sys' \
    'keys:exit\r' 'wait:2' 'keys:o "outermost stays"\r' 'wait:1' \
    'keys:history > hist.txt; sync; echo nest""-end\r' 'until:nest-end:20' 'wait:1' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt ::/root/test/hist.txt "$T/" 2>/dev/null
cat > "$T/want" <<'E2'
in [] /
out 5 [outer] /root/test
ctrl-d 4
loop 130
app 130
prompt
still 6
in system
outermost stays
E2
fail=0
grep -v "^system\|^/root/test> \|^exit" "$T/out.txt" > "$T/got"
diff "$T/want" "$T/got" && echo "ok: exit・Ctrl-D・Ctrl-C" || fail=1
grep -q "system 8" "$T/log" && echo "ok: system(\"sh\")" || { echo "NG: system(\"sh\")"; fail=1; }
if grep -q "X=inner" "$T/hist.txt" && grep -q "X=outer" "$T/hist.txt"; then echo "ok: 履歴"; else echo "NG: 履歴"; cat "$T/hist.txt"; fail=1; fi
[ $fail = 0 ] || tail -45 "$T/log"
exit $fail
