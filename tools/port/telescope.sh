#!/bin/sh
# Telescope（Gemini・Gopher・Finger のブラウザ。ISC ライセンス。third_party/telescope = 0.11）を Monocs でソースのまま
# 動かすためのフォルダを作る（2026-12-13）。nano（tools/port/nano.sh）と同じやり方:
#   1. third_party/telescope を build/port/telescope-src に写し、third_party/patches/telescope/*.patch を当てる
#      （ネットワークの係を fork・exec でなくスレッドで動かす、ev.c のループの状態をスレッドごとに、制御用の
#      AF_UNIX のソケットを使わない、証明書を作る OpenSSL の部分を外す。どれも #ifdef __MONOCS__）
#   2. autoreconf と、Pi 5 で configure を cross として流す（tools/port/monocs-cc。TLS は /usr/lib/tls の libtls と
#      同じ形の関数 = -ltls、画面は -lncursesw。OpenSSL の確かめは「要らない」と答える）
#   3. make でつながることを確かめる（足りない関数がないか。中身は作らない）。そのついでに生成するもの
#      （parse.c（bison）、cmd.gen.c（awk）、emoji-matcher.c、pages.c（pagebundler）、libgrapheme の gen/*.h）を作る
#   4. OUTDIR に、telescope の .c・.h、compat の要るもの、libgrapheme（src と gen の表）、config.h、
#      compile_flags.txt（-ltls -lncursesw）、LICENSE を集める
# 使い方: sh tools/port/telescope.sh [OUTDIR]（既定 build/port/telescope-monocs）。前に make sdimage（build/lib と
#   build/monocs-root）。実機へ: python3 tools/uart/nos.py pushdir OUTDIR /root/apps/telescope、動かすのは telescope
set -e
cd "$(dirname "$0")/../.."
R=$(pwd)
OUT=${1:-build/port/telescope-monocs}
S=$R/build/port/telescope-src
MCC=$R/tools/port/monocs-cc
[ -d build/lib/tls ] && [ -d build/lib/ncursesw ] || { echo "$0: build/lib がない（先に make sdimage）" >&2; exit 1; }
[ -f third_party/telescope/configure.ac ] || { echo "$0: third_party/telescope がない（git submodule update --init）" >&2; exit 1; }
rm -rf "$S"
mkdir -p "$S"
(cd third_party/telescope && git archive --format=tar HEAD) | tar xf - -C "$S"
for p in third_party/patches/telescope/*.patch; do
    patch -s -d "$S" -p1 < "$p"
done
(cd "$S" && autoreconf -fi > autoreconf.log 2>&1) || { echo "$0: autoreconf failed ($S/autoreconf.log)" >&2; exit 1; }
# libgrapheme の表（gen/*.h）は Pi 5 の cc で作る。ライブラリは Monocs のコンパイラで
make -s -C "$S/libgrapheme" CC=cc gen/case.h gen/character.h gen/line.h gen/sentence.h gen/word.h > "$S/libgrapheme-gen.log" 2>&1 ||
    { echo "$0: libgrapheme の表を作れない ($S/libgrapheme-gen.log)" >&2; exit 1; }
make -s -C "$S/libgrapheme" CC="$MCC" BUILD_CC=cc CFLAGS=-std=c99 LDFLAGS= libgrapheme.a > "$S/libgrapheme.log" 2>&1 ||
    { echo "$0: libgrapheme をコンパイルできない ($S/libgrapheme.log)" >&2; exit 1; }
(cd "$S" && ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu \
    CC="$MCC" HOSTCC=cc HOSTCFLAGS=-O2 CFLAGS="-std=gnu17" LIBS="-ltls -lncursesw" \
    CPPFLAGS="-D_GNU_SOURCE -I$R/build/lib/tls -I$R/build/lib/ncursesw" \
    ac_cv_search_RAND_add="none required" ac_cv_search_SSL_CTX_new="none required" \
    --prefix=/root/.local --with-default-editor=nano --with-default-opener=true \
    > configure.log 2>&1) || { echo "$0: configure failed ($S/configure.log)" >&2; exit 1; }
make -C "$S" telescope > "$S/make.log" 2>&1 || { echo "$0: make failed ($S/make.log)" >&2; grep -E "error|undefined" "$S/make.log" | head >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT/compat" "$OUT/libgrapheme/src" "$OUT/libgrapheme/gen"
# telescope の .c は Makefile の telescope_SOURCES と、ないものを置き換える compat の .c（LIBOBJS）
SRCS=$(make -s -C "$S" -f - print-srcs <<'MK'
include Makefile
print-srcs:
	@echo $(filter %.c %.y,$(telescope_SOURCES)) $(LIBOBJS)
MK
)
for f in $SRCS; do
    case "$f" in
    *.y) cp "$S/${f%.y}.c" "$OUT/" ;;
    *'$U.o') b=${f#'${LIBOBJDIR}'}; b=${b%'$U.o'}; cp "$S/compat/$b.c" "$OUT/compat/" ;;
    *.o) b=$(basename "$f" .o); cp "$S/compat/$b.c" "$OUT/compat/" ;;
    *) cp "$S/$f" "$OUT/" ;;
    esac
done
cp "$S"/*.h "$S/LICENSE" "$OUT/"
cp "$S"/compat/*.h "$OUT/compat/"
cp "$S"/libgrapheme/grapheme.h "$S"/libgrapheme/LICENSE "$OUT/libgrapheme/"
cp "$S"/libgrapheme/src/*.c "$S"/libgrapheme/src/*.h "$OUT/libgrapheme/src/"
cp "$S"/libgrapheme/gen/*.h "$OUT/libgrapheme/gen/"
rm -f "$OUT/libgrapheme/gen/"*-test.h
cat > "$OUT/compile_flags.txt" <<'F'
-std=gnu17
-DHAVE_CONFIG_H
-D_GNU_SOURCE
-D_DEFAULT_SOURCE
-I.
-Ilibgrapheme
-ltls
-lncursesw
F
echo "$OUT: $(find "$OUT" -name '*.c' | wc -l) .c files"
