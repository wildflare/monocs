#!/bin/sh
# 落ちたときの表示（2026-12-27）: 画面には原因と行だけ、レジスタの値は dmesg に。ほかのコアの仕事・サービスが
# 落ちても、その場所をアプリの落ちた場所と取り違えないこと
#   sh tools/test/fault/run.sh [KERNEL]     （既定は標準の slimcc 版を QEMU で。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/fault
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
cat > "$T/t.sh" <<'S'
cd /root/test
for m in null ro stack thread job job-null; do echo "== $m"; run fault.c $m; echo "rc $?"; done > out.txt 2>&1
svc start badsvc.c > /dev/null 2>&1
echo "== svc" >> out.txt; run fault.c svc >> out.txt 2>&1; echo "rc $?" >> out.txt
dmesg > log.txt
S
mcopy -i "$P" "$D/fault.c" "$D/badsvc.c" "$T/t.sh" ::/root/test/
python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:sh /root/test/t.sh; sync; echo fault""-ok\r' 'until:fault-ok:120' 'rawtail:30000' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt ::/root/test/log.txt "$T/"
tr -d '\r' < "$T/out.txt" | sed -E 's/\+0x[0-9a-f]+/+OFF/; s/(address 0x)[0-9a-f]{5,}/\1ADDR/' | grep . > "$T/got"
[ -n "${UPDATE:-}" ] && cp "$T/got" "$D/expect.txt"
fail=0
diff "$D/expect.txt" "$T/got" && echo "ok: 画面の表示" || { echo "NG: 画面の表示"; fail=1; }
# その場で画面に出る 1 行（標準エラーではなくコンソールに）は、ほかのコアの仕事 2 回とサービス 1 回だけ
n=$(grep -aoE 'core [0-9] stopped by exception: NULL pointer \(pc 0x' "$T/log" | wc -l)
[ "$n" = 3 ] && echo "ok: ほかのコア" || { echo "NG: ほかのコア ($n)"; fail=1; }
if grep -aqE 'x29 0x|ESR 0x' "$T/log" "$T/out.txt"; then echo "NG: 画面にレジスタ"; fail=1; else echo "ok: 画面にレジスタなし"; fi
n=$(grep -c ' x30 0x' "$T/log.txt")
[ "$n" = 9 ] && echo "ok: dmesg にレジスタ" || { echo "NG: dmesg のレジスタ ($n)"; fail=1; }
[ -n "${KEEP:-}" ] && cp "$T/log" "$T/log.txt" "$T/out.txt" "$KEEP"/
exit $fail
