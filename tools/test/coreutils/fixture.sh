# 試験の作業用のフォルダの中身（run.sh が試験ごとに作り直す）
printf 'banana\napple\ncherry\napple\nBanana\n10\n9\n100\n-5\n2.5\n' > words.txt
printf 'a:b:c\n1:2:3\nxx::yy\nno colon\n' > colon.txt
printf 'one two three\nfour  five\tsix\n' > spaces.txt
printf 'line1\nline2\nline3\n' > a.txt
printf 'line1\nLINE2\nline3\nline4\n' > b.txt
printf 'hello\0world\0' > nul.bin
printf 'k3 b 2\nk1 a 10\nk2 c 1\nk1 b 3\n' > keys.txt
printf '1K\n2M\n512\n3G\n1.5K\n' > human.txt
printf 'v1.10\nv1.9\nv1.2\nv10\n' > ver.txt
mkdir -p d/sub/deep d/empty
printf 'x\n' > d/f1.c
printf 'yy\n' > d/sub/f2.h
printf 'zzz\n' > d/sub/deep/f3.c
: > d/zero.txt
mkdir -p g/d/sub
printf 'one\ntwo foo\nthree\nfoo bar foo\nfive\nsix\nseven foobar\n日本語 foo\n\nlast foo\n' > g/a
printf 'Foo\nxfoo_ foo\nabcabc\na.b\n' > g/b
printf 'foo\nab\n' > g/pats
cp g/a g/d/x.c
cp g/b g/d/sub/y.h
