#!/bin/sh
# mdv だけを Linux・Windows（MSYS2 の MINGW64）で作れるフォルダ build/mdv と build/mdv.zip を作る。make mdv-pack から
# x86_64-w64-mingw32-gcc があれば、mdv.exe も作って入れる
set -e
cd "$(dirname "$0")/../.."
D=build/mdv
rm -rf $D build/mdv.zip
mkdir -p $D/src $D/lib $D/win
cp bin/mdv/*.[ch] $D/src/
cp third_party/md4c/src/md4c.[ch] third_party/md4c/src/entity.[ch] $D/lib/
cp third_party/stb_image/stb_image.h lib/stb_image/stb_image.c $D/lib/
cp tools/mdv/win/* os/libc/wcwidth.c os/libc/wcwidth_table.h $D/win/
cp tools/mdv/Makefile tools/mdv/README.md tools/mdv/build.bat samples/charts.md LICENSE $D/
cp third_party/md4c/LICENSE.md $D/lib/LICENSE-md4c.md
if command -v x86_64-w64-mingw32-gcc > /dev/null; then
    make -s -C $D -j4 CC=x86_64-w64-mingw32-gcc
    rm -rf $D/build
fi
(cd build && python3 -m zipfile -c mdv.zip mdv)
ls -l $D/mdv.exe build/mdv.zip
