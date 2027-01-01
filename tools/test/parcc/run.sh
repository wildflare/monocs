#!/bin/sh
# 1 つのファイルを、空いているコアで手分けしてコンパイルする（os/slimcc/par.c・cc/gen_jobs.c）: できたものが、Linux の 1 コアの
# コンパイルと、コアを借りられないとき（busy.c）と同じか。フォルダ（先に終わったコアが手伝う）、誤り、Ctrl-C で止めた後も
#   sh tools/test/parcc/run.sh [KERNEL]     （QEMU。先に make sdimage と make cc）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); D=$R/tools/test/parcc
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test ::/root/test/dir 2>/dev/null || true
# 互いに呼ぶ、大きさのばらばらな関数
awk 'BEGIN { srand(3); for (k = 0; k < 260; k++) { printf "%sint f%d(int *a, int n) { int s = 0;\n", k % 3 ? "" : "static ", k; m = k % 40 == 7 ? 300 : 12
  for (i = 0; i < m; i++) printf "if (a[%d] > n) s += a[%d] * %d; else a[%d] = s ^ n;\n", i, i + 1, i + 3, i
  if (k) printf "for (int i = 0; i < n; i++) s += f%d(a + i, n - 1);\n", int(rand() * k); print "return s; }" }
  print "int main(void) { int a[400] = {1}; return f259(a, 1) & 1; }" }' > "$T/huge.c"
sed 's/^int main/int other/; s/\bf\([0-9]\)/g\1/g' "$T/huge.c" > "$T/b.c"
echo 'int small(void) { return 1; }' > "$T/a.c"; echo 'int tiny(void) { return 2; }' > "$T/c.c"
{ cat "$T/huge.c"; echo 'int bad(void) { return nothing; }'; } > "$T/bad.c"
cat > "$T/t.sh" <<'S'
cd /root/test
run -n busy.c
cc -c -o p.o huge.c; echo "cc $?"
./busy.c "cc -c -o s.o huge.c"; echo "busy $?"
cmp p.o s.o && echo "same .o"
cc -o p.out dir/huge.c dir/a.c dir/b.c dir/c.c; echo "many $?"
run busy.c "cc -o s.out dir/huge.c dir/a.c dir/b.c dir/c.c"; echo "busy many $?"
cmp p.out s.out && echo "same program"
run huge.c; echo "run $?"
cc -c -o e.o bad.c > /dev/null 2>&1; echo "bad $?"
S
cat > "$T/u.sh" <<'S'
cd /root/test
cc -c -o q.o huge.c; echo "cc after ^C $?"; cmp p.o q.o && echo "same .o after ^C"
cc -o q.out dir/huge.c dir/a.c dir/b.c dir/c.c; cmp p.out q.out && echo "same program after ^C"
time cc -c -o q.o huge.c
S
sed -i 's|^\./busy.c|run busy.c|' "$T/t.sh"
mcopy -i "$P" "$D/busy.c" "$T/huge.c" "$T/bad.c" "$T/t.sh" "$T/u.sh" ::/root/test/; mcopy -i "$P" "$T/huge.c" "$T/a.c" "$T/b.c" "$T/c.c" ::/root/test/dir/
python3 "$R/tools/test/qterm.py" "${1:-$R/build/kslim/kernel8.img}" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:sh /root/test/t.sh > /root/test/out.txt 2>&1; echo part""-1\r' 'until:part-1:150' \
    'keys:cd /root/test; while :; do cc -o x.out dir/huge.c dir/a.c dir/b.c dir/c.c; cc -c -o x.o huge.c; done\r' 'wait:3.3' 'keys:\x03' 'wait:3' \
    'keys:\x03\r' 'keys:sh /root/test/u.sh > /root/test/out2.txt 2>&1; sync; echo part""-2\r' 'until:part-2:150' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/out.txt ::/root/test/out2.txt ::/root/test/p.o "$T/" || { tail -30 "$T/log"; exit 1; }
cat "$T/out.txt" "$T/out2.txt" | tr -d '\r' > "$T/all"
(cd "$T" && "$R/cc/slimcc-monocs" -c -o l.o huge.c && cmp l.o p.o && echo "same as Linux") >> "$T/all" 2>&1 || true
grep -E '^(real|user)' "$T/all" | tr '\n' ' '; echo
grep -vE '^(real|user|sys|$)' "$T/all" > "$T/got"
diff "$D/expect.txt" "$T/got" && echo "ok: parcc" || { echo "NG: parcc"; exit 1; }
