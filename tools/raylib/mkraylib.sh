#!/bin/sh
# /usr/lib/raylib（-lraylib）を OUT に作る: 本物の raylib（third_party/raylib。無改造）の要るソースにパッチを当て、
# 端末用の差し込み口（lib/raylib）を足す。Linux でも同じフォルダを gcc でコンパイルできる（tools/test/raylib/run.sh）
#   sh tools/raylib/mkraylib.sh OUT
set -e
cd "$(dirname "$0")/../.."
OUT=$1
R=third_party/raylib
[ -f "$R/src/raylib.h" ] || { echo "$0: git submodule update --init third_party/raylib" >&2; exit 1; }
rm -rf "$OUT"
mkdir -p "$OUT/src/external" "$OUT/src/platforms"
for f in rcore.c rshapes.c rtextures.c rtext.c rmodels.c config.h rcamera.h rgestures.h; do cp "$R/src/$f" "$OUT/src/"; done
for f in cgltf m3d par_shapes qoi rlsw rltexgpu rprand sdefl sinfl stb_image stb_image_resize2 stb_image_write stb_perlin \
    stb_rect_pack stb_truetype tinyobj_loader_c vox_loader; do cp "$R/src/external/$f.h" "$OUT/src/external/"; done
cp "$R/src/raylib.h" "$R/src/raymath.h" "$R/src/rlgl.h" "$R/LICENSE" "$OUT/"
patch -s -d "$OUT" -p1 < third_party/patches/raylib/0001-monocs.patch
cp lib/raylib/rcore_terminal.c "$OUT/src/platforms/"
cp lib/raylib/term*.[ch] lib/raylib/swthreads.h lib/raylib/noaudio.c "$OUT/src/"
cp lib/raylib/compile_flags.txt lib/raylib/.runignore "$OUT/"
