#!/bin/sh
# SD カードの /usr/lib に入れる共有のライブラリを build/lib/ に集める（tools/mkimg.sh と、実機に送るときに使う）。
#   /usr/lib/bearssl   BearSSL（third_party/bearssl。無改造）のうち lib/bearssl/files.txt のソースと、ヘッダー、
#                  LICENSE.txt、Monocs 用の compile_flags.txt（lib/bearssl/）
#   /usr/lib/tls       TLS でつなぐ薄い層（lib/tls/。monocs_tls.h）
#   /usr/lib/inflate   gzip・zlib の展開（lib/inflate/。monocs_inflate.h。自作）
#   /usr/lib/iconv     文字コードの変換（lib/iconv/。iconv.h。自作。2026-12-26 までカーネルにあった）
#   /usr/lib/gpio      GPIO（lib/gpio/。monocs_gpio.h。自作）
#   /usr/lib/i2c       I2C のマスター（lib/i2c/。monocs_i2c.h。自作。/lib/gpio を使う）
#   /usr/lib/spi       SPI のマスター（lib/spi/。monocs_spi.h。自作。/lib/gpio を使う）
#   /usr/lib/softuart  ソフトウェアの UART（lib/softuart/。monocs_softuart.h。自作。/lib/gpio を使う）
#   /usr/lib/pwm       ハードウェアの PWM（lib/pwm/。monocs_pwm.h。自作。/lib/gpio を使う）
#   /usr/lib/qpu       GPU の QPU とアセンブラ（lib/qpu/。monocs_qpu.h。自作。Zero 2 W のための関数）
#   /usr/lib/event     libevent 2.1.12（third_party/libevent。無改造）。lib/event/files.txt のソースを src/、ヘッダーを
#                      上（event.h・evhttp.h など）と event2/、Monocs 用の設定（lib/event/event2/event-config.h、
#                      evconfig-private.h）、compile_flags.txt。-levent_core・-levent_extra・-levent_pthreads も同じもの
#   /usr/lib/mbedtls   mbedTLS 3.6（third_party/mbedtls。無改造）。library の .c・.h を src/、公開のヘッダーを上（mbedtls/・
#                      psa/）。設定は lib/mbedtls/mbedtls_config.h（元の設定を mbedtls_config_default.h の名前で読んで変える）、
#                      乱数の元 lib/mbedtls/monocs_entropy.c、LICENSE
#   /usr/lib/z         zlib 1.4（third_party/zlib。無改造。-lz）。zlib.h・zconf.h を上、.c と中だけのヘッダーを src/。
#                      zconf.h は zlib の configure と同じく HAVE_UNISTD_H・HAVE_STDARG_H を 1 にしたもの
#   /usr/lib/nghttp2   nghttp2 1.72.0（third_party/nghttp2。無改造。-lnghttp2。MIT）。HTTP/2 の枠とヘッダーの圧縮（curl が使う）。
#                      公開のヘッダーを上の nghttp2/、.c と中だけのヘッダーを src/。nghttp2ver.h は configure.ac の版から
#   /usr/lib/curl      libcurl 8.24.0（third_party/curl。無改造。tools/curl/mkcurl.sh。-lcurl）。curl のコマンド
#                      （/usr/bin/curl）は build/curl-bin に作る
#   /usr/lib/pcap      libpcap 1.11.1（third_party/libpcap。無改造。tools/tcpdump/mktcpdump.sh。-lpcap）。tcpdump のコマンド
#                      （/usr/bin/tcpdump）は build/tcpdump-bin に作る
#   /usr/lib/lzma      XZ Utils 5.8.5 の liblzma（third_party/xz。無改造。-llzma。0BSD）。/usr/lib/xzcli は xz のコマンドの本体
#   /usr/lib/zstd      Zstandard 1.6.0（third_party/zstd。無改造。-lzstd。BSD）。/usr/lib/zstdcli は zstd のコマンドの本体
#   /usr/lib/ncursesw  ncurses 6.6（third_party/ncurses。無改造）。configure と生成は tools/ncurses/mkncurses.sh。
#                      -lncurses・-ltinfo・-ltinfow も同じもの
#   /usr/lib/md4c      MD4C 0.6.0（third_party/md4c。無改造。-lmd4c。MIT）。マークダウンを読む（md4c.h）、HTML にする
#                      （md4c-html.h）、&amp; などの文字の表（entity.h）。mdv が使う
#   /usr/lib/stb_image stb_image 2.34（third_party/stb_image。無改造。-lstb_image）。PNG・JPEG などを読む。mdv が使う
#   /usr/lib/raylib    raylib 6.2（third_party/raylib。パッチは third_party/patches/raylib、端末用の部分は lib/raylib。
#                      tools/raylib/mkraylib.sh。-lraylib。zlib ライセンス）
# 実機に送る:  sh tools/tls/mklib.sh && python3 tools/uart/nos.py pushdir build/lib /lib
set -eu
cd "$(dirname "$0")/../.."
OUT=build/lib
B=third_party/bearssl
rm -rf "$OUT"
mkdir -p "$OUT/bearssl/inc" "$OUT/bearssl/src" "$OUT/tls" "$OUT/inflate" "$OUT/iconv" "$OUT/gpio" "$OUT/i2c" "$OUT/spi" "$OUT/softuart" "$OUT/pwm" "$OUT/qpu"
cp "$B"/inc/*.h "$OUT/bearssl/inc/"
cp "$B"/src/*.h "$OUT/bearssl/src/"
cp "$B/LICENSE.txt" lib/bearssl/compile_flags.txt "$OUT/bearssl/"
grep -v '^#' lib/bearssl/files.txt | while read -r f; do
    mkdir -p "$OUT/bearssl/$(dirname "$f")"
    cp "$B/$f" "$OUT/bearssl/$f"
done
cp lib/tls/* "$OUT/tls/"
cp lib/inflate/* "$OUT/inflate/"
cp lib/iconv/* "$OUT/iconv/"
cp lib/gpio/* "$OUT/gpio/"
cp lib/i2c/* "$OUT/i2c/"
cp lib/spi/* "$OUT/spi/"
cp lib/softuart/* "$OUT/softuart/"
cp lib/pwm/* "$OUT/pwm/"
cp lib/qpu/* "$OUT/qpu/"
E=third_party/libevent
mkdir -p "$OUT/event/src" "$OUT/event/event2" "$OUT/event/compat/sys"
grep -v '^#' lib/event/files.txt | while read -r f; do cp "$E/$f" "$OUT/event/src/"; done
cp "$E"/*.h "$OUT/event/src/"
cp "$E"/include/*.h "$OUT/event/"
cp "$E"/include/event2/*.h lib/event/event2/event-config.h "$OUT/event/event2/"
cp "$E"/compat/sys/queue.h "$OUT/event/compat/sys/"
cp "$E/LICENSE" lib/event/compile_flags.txt lib/event/evconfig-private.h lib/event/.runignore "$OUT/event/"
# Linux の libevent_core・libevent_extra・libevent_pthreads の名前でも（-levent と同じもの）
for n in event_core event_extra event_pthreads; do
    mkdir -p "$OUT/$n"
    printf -- '-levent\n' > "$OUT/$n/compile_flags.txt"
    printf '// -l%s は -levent と同じ（/usr/lib/event。2026-12-04）\n' "$n" > "$OUT/$n/$n.c"
done
# mbedTLS（-lmbedtls。Linux の -lmbedx509・-lmbedcrypto の名前でも）
M=third_party/mbedtls
mkdir -p "$OUT/mbedtls/src" "$OUT/mbedtls/mbedtls" "$OUT/mbedtls/psa"
cp "$M"/library/*.c "$M"/library/*.h lib/mbedtls/monocs_entropy.c "$OUT/mbedtls/src/"
cp "$M"/include/mbedtls/*.h "$OUT/mbedtls/mbedtls/"
cp "$M"/include/psa/*.h "$OUT/mbedtls/psa/"
mv "$OUT/mbedtls/mbedtls/mbedtls_config.h" "$OUT/mbedtls/mbedtls/mbedtls_config_default.h"
cp lib/mbedtls/mbedtls_config.h "$OUT/mbedtls/mbedtls/"
cp "$M/LICENSE" lib/mbedtls/compile_flags.txt "$OUT/mbedtls/"
for n in mbedx509 mbedcrypto; do
    mkdir -p "$OUT/$n"
    printf -- '-lmbedtls\n' > "$OUT/$n/compile_flags.txt"
    printf '// -l%s は -lmbedtls と同じ（/usr/lib/mbedtls。2026-12-13）\n' "$n" > "$OUT/$n/$n.c"
done
# zlib（-lz）。zconf.h は zlib の configure と同じ書き換え（unistd.h と stdarg.h がある）
Z=third_party/zlib
mkdir -p "$OUT/z/src"
cp "$Z"/*.c "$OUT/z/src/"
for h in "$Z"/*.h; do
    case "$h" in */zlib.h|*/zconf.h) ;; *) cp "$h" "$OUT/z/src/" ;; esac
done
cp "$Z/zlib.h" "$Z/LICENSE" lib/z/compile_flags.txt "$OUT/z/"
sed -e "/^#if HAVE_UNISTD_H-0.* may be/s/ HAVE_UNISTD_H-0\(.*\) may be/ 1\1 was/" \
    -e "/^#if HAVE_STDARG_H-0.* may be/s/ HAVE_STDARG_H-0\(.*\) may be/ 1\1 was/" "$Z/zconf.h" > "$OUT/z/zconf.h"
# nghttp2（-lnghttp2。curl の HTTP/2）。nghttp2ver.h は configure と同じ中身（版は configure.ac の AC_INIT から）
H2=third_party/nghttp2
mkdir -p "$OUT/nghttp2/nghttp2" "$OUT/nghttp2/src"
cp "$H2"/lib/*.c "$H2"/lib/*.h "$OUT/nghttp2/src/"
cp "$H2/lib/includes/nghttp2/nghttp2.h" "$OUT/nghttp2/nghttp2/"
cp "$H2/COPYING" lib/nghttp2/compile_flags.txt "$OUT/nghttp2/"
V=$(sed -n 's/^AC_INIT(\[nghttp2\], \[\([0-9.]*\).*/\1/p' "$H2/configure.ac")
[ -n "$V" ] || { echo "$0: nghttp2 の版が読めない" >&2; exit 1; }
VN=$(echo "$V" | { IFS=. read -r a b c; printf '0x%02x%02x%02x' "$a" "$b" "$c"; })
sed -e "s/@PACKAGE_VERSION@/$V/" -e "s/@PACKAGE_VERSION_NUM@/$VN/" "$H2/lib/includes/nghttp2/nghttp2ver.h.in" > "$OUT/nghttp2/nghttp2/nghttp2ver.h"
# MD4C（-lmd4c）と stb_image（-lstb_image）
mkdir -p "$OUT/md4c" "$OUT/stb_image"
cp third_party/md4c/src/*.c third_party/md4c/src/*.h third_party/md4c/LICENSE.md lib/md4c/compile_flags.txt "$OUT/md4c/"
cp third_party/stb_image/* lib/stb_image/* "$OUT/stb_image/"
# raylib（-lraylib）
sh tools/raylib/mkraylib.sh "$OUT/raylib"
# XZ Utils（-llzma と、xz のコマンドの本体 /usr/lib/xzcli。/usr/bin/xz・unxz・xzcat は -lxzcli を読むだけ）。
# ファイルの一覧（lib/lzma/files.txt・lib/xzcli/files.txt）と config.h は、Pi 5 で configure・make を流して作った
# （tools/port/monocs-cc。2026-12-18）。src/ はフォルダの形のまま
X=third_party/xz
mkdir -p "$OUT/lzma/lzma" "$OUT/xzcli"
cp "$X"/src/liblzma/api/lzma.h "$OUT/lzma/"
cp "$X"/src/liblzma/api/lzma/*.h "$OUT/lzma/lzma/"
cp "$X/COPYING" "$X/COPYING.0BSD" lib/lzma/config.h lib/lzma/compile_flags.txt "$OUT/lzma/"
cp "$X/COPYING" "$X/COPYING.0BSD" "$X/COPYING.GPLv2" lib/xzcli/config.h lib/xzcli/compile_flags.txt "$OUT/xzcli/"
for d in lzma xzcli; do
    grep -v '^#' lib/$d/files.txt | while read -r f; do
        mkdir -p "$OUT/$d/$(dirname "$f")"
        cp "$X/$f" "$OUT/$d/$f"
    done
done
for h in $(cd "$X" && find src/common src/liblzma -name '*.h' ! -path '*/api/*'); do
    mkdir -p "$OUT/lzma/$(dirname "$h")"
    cp "$X/$h" "$OUT/lzma/$h"
done
for h in $(cd "$X" && find src/common src/xz -name '*.h'); do
    mkdir -p "$OUT/xzcli/$(dirname "$h")"
    cp "$X/$h" "$OUT/xzcli/$h"
done
# Zstandard（-lzstd と、zstd のコマンドの本体 /usr/lib/zstdcli）。ライブラリは lib/ を src/ に（common・compress・
# decompress・dictBuilder。古い形式の legacy と x86 のアセンブリは使わない）、公開のヘッダーを上に。zstdcli は
# programs/ と、それが ../lib/ で読むヘッダーだけの lib/（ライブラリの .c は -lzstd から）
Zs=third_party/zstd
mkdir -p "$OUT/zstd/src" "$OUT/zstdcli/programs" "$OUT/zstdcli/lib"
for d in common compress decompress dictBuilder; do
    mkdir -p "$OUT/zstd/src/$d"
    cp "$Zs"/lib/$d/*.c "$Zs"/lib/$d/*.h "$OUT/zstd/src/$d/"
    mkdir -p "$OUT/zstdcli/lib/$d"
    cp "$Zs"/lib/$d/*.h "$OUT/zstdcli/lib/$d/"
done
cp "$Zs"/lib/zstd.h "$Zs"/lib/zdict.h "$Zs"/lib/zstd_errors.h "$OUT/zstd/src/"
cp "$Zs"/lib/zstd.h "$Zs"/lib/zdict.h "$Zs"/lib/zstd_errors.h "$OUT/zstd/"
cp "$Zs"/lib/zstd.h "$Zs"/lib/zdict.h "$Zs"/lib/zstd_errors.h "$OUT/zstdcli/lib/"
cp "$Zs"/programs/*.c "$Zs"/programs/*.h "$OUT/zstdcli/programs/"
cp "$Zs/LICENSE" "$Zs/COPYING" lib/zstd/compile_flags.txt "$OUT/zstd/"
cp "$Zs/LICENSE" "$Zs/COPYING" lib/zstdcli/compile_flags.txt "$OUT/zstdcli/"
# libcurl（-lcurl）と curl のコマンド（build/curl-bin。tools/mkimg.sh が /usr/bin/curl に入れる）
sh tools/curl/mkcurl.sh "$OUT/curl" build/curl-bin
# libpcap（-lpcap）と tcpdump のコマンド（build/tcpdump-bin。/usr/bin/tcpdump に入れる）
sh tools/tcpdump/mktcpdump.sh "$OUT/pcap" build/tcpdump-bin
# ncurses（-lncursesw。Linux の -lncurses・-ltinfo の名前でも）
sh tools/ncurses/mkncurses.sh "$OUT/ncursesw"
for n in ncurses tinfo tinfow; do
    mkdir -p "$OUT/$n"
    printf -- '-lncursesw\n' > "$OUT/$n/compile_flags.txt"
    printf '// -l%s は -lncursesw と同じ（/usr/lib/ncursesw。2026-12-04）\n' "$n" > "$OUT/$n/$n.c"
done
echo "mklib: $OUT（$(find "$OUT" -type f | wc -l) ファイル、$(du -sk "$OUT" | cut -f1) KB）"
