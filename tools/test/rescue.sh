#!/bin/sh
# 非常用のシェル（os/kernel/kshell.c の rescue_shell）: /usr/bin/sh を動かせないとき「rescue>」になり、カーネルの
# コマンドとプログラムのパスが動き、/usr/bin/sh を直して exit すると戻ること。QEMU
#   sh tools/test/rescue.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
# A: /usr/bin/sh がない（名前を変えておき、rescue> の中で /usr/bin/mv.c で戻す）
# B: /usr/bin/sh/sh.c がコンパイルできない（誤りを出して rescue> になる）
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0
# qterm.py の rawtail（送られたバイト列を Python の bytes の形で出す）を文字に戻す
text() {
    python3 -c "import ast,sys
for l in open(sys.argv[1], errors='replace'):
    if l.startswith(\"b'\") or l.startswith('b\"'): sys.stdout.write(ast.literal_eval(l.strip()).decode(errors='replace').replace('\r', ''))
    elif 'TIMEOUT' in l: sys.stdout.write(l)" "$1"
}
want() {    # want FILE 数 パターン 説明
    c=$(grep -c -- "$3" "$1" || true)
    if [ "$c" -ge "$2" ]; then echo "ok: $4"; else echo "NG: $4（$3 が $c 回）"; fail=1; fi
}

# ---- A: /usr/bin/sh がない ----
cp "$R/build/sdcard.img" "$T/a.img"
mmove -i "$T/a.img@@1048576" ::/usr/bin/sh ::/usr/bin/sh.bak || exit 1
python3 "$R/tools/test/qterm.py" "$K" "$T/a.img" 40 120 'until:rescue> :180' \
    'keys:uptime\r' 'until:idle:30' \
    'keys:help\r' 'until:exit :30' \
    'keys:/usr/bin/echo.c hi from rescue\r' 'until:hi from rescue:120' \
    'keys:echo no\r' 'until:help で一覧:30' \
    'keys:abc\x03' 'until:rescue> :30' \
    'keys:cd /usr\r' 'until:rescue> :30' \
    'keys:/usr/bin/ls.c -1 bin\r' 'until:rescue> :120' \
    'keys:exit\r' 'until:rescue> :180' \
    'keys:/usr/bin/mv.c /usr/bin/sh.bak /usr/bin/sh\r' 'until:rescue> :120' \
    'keys:exit\r' 'wait:3' 'keys:echo back""-in-sh; cd /\r' 'until:back-in-sh:180' 'wait:2' \
    'rawtail:60000' > "$T/a.log" 2>&1 || true
text "$T/a.log" > "$T/a.txt"
want "$T/a.txt" 2 "を動かせません。非常用のシェル" "A: /usr/bin/sh がないと rescue> になる（exit してもまだないので、もう一度）"
want "$T/a.txt" 1 "core 0 idle" "A: カーネルのコマンド（uptime）"
want "$T/a.txt" 1 "^  PATH  " "A: help"
want "$T/a.txt" 1 "^hi from rescue" "A: プログラムのパス（/usr/bin/echo.c）"
want "$T/a.txt" 1 "^echo: コマンドがありません" "A: シェルの組み込みはない"
want "$T/a.txt" 1 "rescue> abc^C" "A: Ctrl-C で行を捨てる"
want "$T/a.txt" 1 "sh\.[bB][aA][kK]" "A: cd と相対パス（ls -1 bin に sh.bak）"
want "$T/a.txt" 1 "^back-in-sh" "A: 直して exit すると /usr/bin/sh に戻る"

# ---- B: sh.c がコンパイルできない ----
cp "$R/build/sdcard.img" "$T/b.img"
printf 'int main(void) { return x; }\n' > "$T/bad.c"
mcopy -o -i "$T/b.img@@1048576" "$T/bad.c" ::/usr/bin/sh/sh.c || exit 1
python3 "$R/tools/test/qterm.py" "$K" "$T/b.img" 40 120 'until:rescue> :180' \
    'keys:/usr/bin/echo.c ok  b\r' 'until:ok b:120' 'rawtail:30000' > "$T/b.log" 2>&1 || true
text "$T/b.log" > "$T/b.txt"
want "$T/b.txt" 1 "sh.c:1:.*error" "B: コンパイルの誤りを出す"
want "$T/b.txt" 1 "を動かせません。非常用のシェル" "B: rescue> になる"
want "$T/b.txt" 1 "^ok b$" "B: rescue> でプログラムが動く（語は空白で分ける）"
[ -n "${KEEP:-}" ] && cp "$T/a.txt" "$KEEP.a" && cp "$T/b.txt" "$KEEP.b"
grep -q TIMEOUT "$T/a.txt" "$T/b.txt" && { echo "NG: 待ちの時間切れ"; grep TIMEOUT "$T/a.txt" "$T/b.txt"; fail=1; }
[ $fail = 0 ] && echo "rescue: ok"
exit $fail
