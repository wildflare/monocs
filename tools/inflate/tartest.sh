#!/bin/sh
# /bin/tar・/bin/gunzip のテスト（tar は xz・zstd も。liblzma・zstd は build/lib の写しを使うので、先に
# sh tools/tls/mklib.sh）（Linux。GCC の検査付きでコンパイルして、GNU tar・gzip と比べる）:
#   sh tools/inflate/tartest.sh
set -u
cd "$(dirname "$0")/../.."
R=$(pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
CF="-std=gnu23 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Ilib/inflate"
L=build/lib
[ -f $L/lzma/config.h ] && [ -d $L/zstd/src ] || { echo "$0: 先に sh tools/tls/mklib.sh"; exit 1; }
# liblzma と zstd は検査なしで先にコンパイルしておく（大きいので）
mkdir -p "$T/obj"
(cd $L/lzma && for f in $(grep -v '^#' "$R/lib/lzma/files.txt"); do
    gcc -std=gnu17 -O2 -w -DHAVE_CONFIG_H -DTUKLIB_SYMBOL_PREFIX=lzma_ -I. -Isrc -Isrc/common \
        $(for d in common check lz rangecoder lzma delta simple; do printf ' -Isrc/liblzma/%s' $d; done) \
        -c "$f" -o "$T/obj/lz-$(basename "$f" .c).o" || exit 1
done) || exit 1
for f in $L/zstd/src/*/*.c; do
    gcc -std=gnu17 -O2 -w -DZSTD_MULTITHREAD -DZSTD_LEGACY_SUPPORT=0 -DZSTD_DISABLE_ASM -c "$f" \
        -o "$T/obj/zs-$(basename "$f" .c).o" || exit 1
done
gcc $CF -I$L/lzma -I$L/zstd -o "$T/tar" bin/tar/tar.c lib/inflate/inflate.c "$T"/obj/*.o -lpthread || exit 1
gcc $CF -o "$T/gunzip" bin/gunzip/gunzip.c lib/inflate/inflate.c || exit 1
gcc $CF -o "$T/zcat" bin/zcat/zcat.c lib/inflate/inflate.c || exit 1
cd "$T"
fail=0
ng() { fail=$((fail + 1)); echo "FAIL $*"; }
# 材料: リポジトリの一部と、長い名前・深いフォルダ・空のファイル・空のフォルダ
mkdir -p src/pkg && cp -r "$R/bin" "$R/lib" "$R/services" src/pkg/
long=$(printf 'd%.0s' $(seq 1 60)); mkdir -p "src/pkg/$long/$long/$long" src/pkg/emptydir
echo deep > "src/pkg/$long/$long/$long/file-with-a-rather-long-name-to-go-over-one-hundred-characters-in-total.txt"
: > src/pkg/empty.txt
head -c 1000000 /dev/urandom > src/pkg/random.bin
ln -s empty.txt src/pkg/link 2>/dev/null
for fmt in gnu ustar pax; do
    # ustar は長い名前を入れられないので、その分は警告になる（材料から外れるだけ）
    (cd src && tar --format=$fmt -cf ../a-$fmt.tar pkg 2>/dev/null); gzip -c a-$fmt.tar > a-$fmt.tar.gz
    xz -T1 -c a-$fmt.tar > a-$fmt.tar.xz; zstd -q -c a-$fmt.tar > a-$fmt.tar.zst
    for f in a-$fmt.tar a-$fmt.tar.gz a-$fmt.tar.xz a-$fmt.tar.zst; do
        mkdir want-$f got-$f
        tar -xf $f -C want-$f; ./tar xf $f -C got-$f 2> err-$f
        rm -f want-$f/pkg/link      # リンクは展開しない（飛ばして警告）
        diff -r want-$f got-$f > /dev/null || ng "extract $f"
        grep -q "links are not supported" err-$f || ng "link warning $f"
        tar -tf $f | sort > l1; ./tar tf $f | sort > l2; cmp -s l1 l2 || ng "list $f"
    done
done
mkdir s1 s2; tar -xf a-gnu.tar.gz -C s1 --strip-components=2 pkg/bin; ./tar xzf a-gnu.tar.gz -C s2 --strip-components=2 pkg/bin 2>/dev/null
diff -r s1 s2 > /dev/null && [ -f s2/ls.c ] || ng "strip-components and member"
mkdir p1; (cd p1 && ../tar xz < ../a-pax.tar.gz 2>/dev/null); rm -f want-a-pax.tar.gz/pkg/link; diff -r want-a-pax.tar.gz p1 > /dev/null || ng "stdin"
# xz・zstd: 標準入力、J・--zstd、続けて並んだもの（xz -T2 は複数のブロック）、xz の -9e
mkdir x1; (cd x1 && ../tar xJ < ../a-pax.tar.xz 2>/dev/null); diff -r want-a-pax.tar.gz x1 > /dev/null || ng "xz stdin"
mkdir z1; ./tar --zstd -xf a-pax.tar.zst -C z1 2>/dev/null; diff -r want-a-pax.tar.gz z1 > /dev/null || ng "zstd --zstd"
head -c 600000 a-gnu.tar > half1; tail -c +600001 a-gnu.tar > half2
{ xz -c half1; xz -c half2; } > cat.tar.xz; { zstd -q -c half1; zstd -q -c half2; } > cat.tar.zst
for f in cat.tar.xz cat.tar.zst; do
    mkdir w-$f; ./tar xf $f -C w-$f 2>/dev/null; diff -r want-a-gnu.tar w-$f > /dev/null || ng "concatenated $f"
done
xz -T2 --block-size=200000 -9e -c a-gnu.tar > mt.tar.xz; zstd -q -19 --long -c a-gnu.tar > l.tar.zst
for f in mt.tar.xz l.tar.zst; do
    mkdir w-$f; ./tar xf $f -C w-$f 2>/dev/null; diff -r want-a-gnu.tar w-$f > /dev/null || ng "options $f"
done
# 日時
[ "$(stat -c %Y got-a-gnu.tar/pkg/empty.txt)" = "$(stat -c %Y src/pkg/empty.txt)" ] || ng "mtime"
# 外に書かせない
python3 - <<'PY'
import tarfile, io
t = tarfile.open('evil.tar', 'w')
for name in ('../escape.txt', '/tmp/abs-escape-test.txt', 'ok/../../escape2.txt', 'fine.txt'):
    i = tarfile.TarInfo(name); d = b'x'; i.size = 1; t.addfile(i, io.BytesIO(d))
t.close()
PY
mkdir jail; ./tar xf evil.tar -C jail 2> evil.err
[ ! -e escape.txt ] && [ ! -e escape2.txt ] && [ -f jail/fine.txt ] && [ -f jail/tmp/abs-escape-test.txt ] || ng "path traversal"
# 壊れたもの・途中で切れたもの（落ちずに、失敗を返す）
head -c 3000 a-gnu.tar.gz > cut.tar.gz; mkdir c1; ./tar xf cut.tar.gz -C c1 2>/dev/null && ng "truncated gzip accepted"
head -c 5000 a-gnu.tar > cut.tar; mkdir c2; ./tar xf cut.tar -C c2 2>/dev/null && ng "truncated tar accepted"
head -c 30000 a-gnu.tar.xz > cut.tar.xz; mkdir c3; ./tar xf cut.tar.xz -C c3 2>/dev/null && ng "truncated xz accepted"
head -c 30000 a-gnu.tar.zst > cut.tar.zst; mkdir c4; ./tar xf cut.tar.zst -C c4 2>/dev/null && ng "truncated zstd accepted"
cp a-gnu.tar.xz bad.tar.xz; printf 'XXXX' | dd of=bad.tar.xz bs=1 seek=5000 conv=notrunc 2>/dev/null
mkdir c5; ./tar xf bad.tar.xz -C c5 2>/dev/null && ng "corrupt xz accepted"
cp a-gnu.tar.zst bad.tar.zst; printf 'XXXX' | dd of=bad.tar.zst bs=1 seek=5000 conv=notrunc 2>/dev/null
mkdir c6; ./tar xf bad.tar.zst -C c6 2>/dev/null && ng "corrupt zstd accepted"
head -c 4096 /dev/urandom > junk; ./tar tf junk 2>/dev/null && ng "junk accepted"
# gunzip・zcat
cp a-gnu.tar.gz g.tar.gz; ./gunzip g.tar.gz && cmp -s g.tar a-gnu.tar && [ ! -e g.tar.gz ] || ng "gunzip"
cp a-gnu.tar.gz k.tgz; ./gunzip -k k.tgz && cmp -s k.tar a-gnu.tar && [ -e k.tgz ] || ng "gunzip -k .tgz"
./zcat a-gnu.tar.gz | cmp -s - a-gnu.tar || ng "zcat"
./gunzip -c < a-gnu.tar.gz | cmp -s - a-gnu.tar || ng "gunzip stdin"
cp a-gnu.tar.gz e.tar.gz; : > e.tar; ./gunzip e.tar.gz 2>/dev/null && ng "gunzip overwrote"
[ $fail -eq 0 ] && echo "tar test: すべて成功" || echo "tar test: NG ($fail)"
exit $fail
