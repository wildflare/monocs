# xz・zstd の試験の本体（Linux の xz・zstd と、Monocs の /usr/bin/xz・zstd で同じ出力になること。run.sh）
for f in text.txt random.bin empty.txt; do
    xz -dc $f.xz | sha256sum
    zstd -dc $f.zst | sha256sum
    xzcat $f.xz | sha256sum
    zstdcat $f.zst | sha256sum
done
cp text.txt m.txt
xz m.txt; echo "xz $?"; ls m.txt*
unxz m.txt.xz; echo "unxz $?"; sha256sum m.txt
cp random.bin r.bin
zstd -q --rm r.bin; echo "zstd $?"; ls r.bin*
unzstd -q r.bin.zst; echo "unzstd $?"; sha256sum r.bin
xz -6e -c text.txt > t9.xz; echo "xz -6e $?"
zstd -q -19 -c text.txt > t19.zst; echo "zstd -19 $?"
xz -c empty.txt > e.xz; zstd -q -c empty.txt > e.zst
xz -t t9.xz; echo "xz -t $?"
zstd -q -t t19.zst; echo "zstd -t $?"
xz -dc bad.xz > /dev/null 2>&1; echo "bad xz $?"
zstd -dc bad.zst > /dev/null 2>&1; echo "bad zstd $?"
xz -dc cut.xz > /dev/null 2>&1; echo "cut xz $?"
zstd -dc cut.zst > /dev/null 2>&1; echo "cut zstd $?"
cat text.txt | xz | xz -d | sha256sum
cat text.txt | zstd -q | zstd -dq | sha256sum
mkdir x z
tar xf pkg.tar.xz -C x; echo "tar xz $?"
tar xf pkg.tar.zst -C z; echo "tar zst $?"
cd x; find . -type f | sort | xargs sha256sum; cd ..
cd z; find . -type f | sort | xargs sha256sum; cd ..
