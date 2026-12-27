#!/bin/sh
# jq が Linux と同じに動くか: 公式の試験（third_party/jq/tests/*.test。jq --run-tests）と、コマンドとしての使い方（script.sh）
#   sh tools/test/jq/run.sh [KERNEL|hw]    （既定は標準の slimcc 版を QEMU で。先に make sdimage。
#                                         Linux の jq もここで作る。hw は NOS_HOST の実機）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}; S=$R/third_party/jq; L=$R/build/jq-linux
[ -x "$L/jq" ] || {     # mkjq.sh の写し（autoreconf まで済んだもの）から
    rm -rf "$L"; cp -r "$R/build/jq-gen" "$L"
    (cd "$L" && make distclean; ./configure --with-oniguruma=builtin --disable-docs --disable-shared \
        --disable-maintainer-mode && make -j4) > "$L.log" 2>&1 || { echo "Linux の jq を作れない（$L.log）"; exit 1; }
}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/in" "$T/lx"
cp -r "$S"/tests/modules "$S"/tests/*.test "$R/tools/test/jq/script.sh" "$T/in/"
cat > "$T/in/all.sh" <<'A'
for t in base64 uri optional manonig onig man jq; do PAGER=less LC_ALL=C jq -L modules --run-tests $t.test > $t.out 2>&1; echo "rc $?" >> $t.out; done
sh script.sh > script.out 2>&1
A
cp -r "$T/in/." "$T/lx/"
(cd "$T/lx" && PATH="$L:$PATH" sh all.sh)
OUTS='base64 uri optional manonig onig man jq script'
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    $N pushdir "$T/in" /tmp/jqt > /dev/null
    $N --timeout 300 cmd 'cd /tmp/jqt; sh all.sh' > /dev/null
    for f in $OUTS; do $N cmd "cat /tmp/jqt/$f.out" | tr -d '\r' > "$T/$f.out"; done
else
    cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
    mmd -i "$P" ::/root/test 2>/dev/null || true
    mcopy -s -i "$P" "$T"/in/* ::/root/test/
    python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' \
        'keys:cd /root/test; sh all.sh; echo jqt""-ok\r' 'until:jqt-ok:400' > "$T/log" 2>&1 || true
    for f in $OUTS; do mcopy -n -i "$P" "::/root/test/$f.out" "$T/" 2>/dev/null || echo "($f.out がない)"; done
fi
fail=0
for f in $OUTS; do
    if diff -a "$T/lx/$f.out" "$T/$f.out" > "$T/d" 2>&1; then echo "ok: $f = Linux ($(grep -a ' tests passed' "$T/$f.out" || echo "$(wc -l < "$T/$f.out") 行"))"
    else echo "DIFF: $f (< Linux, > Monocs)"; head -40 "$T/d"; fail=1; fi
done
exit $fail
