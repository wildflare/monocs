#!/bin/sh
# SD カードの /usr/lib に入れる共有のライブラリを build/lib/ に集める（tools/mkimg.sh と、実機に送るときに使う）。
#   /usr/lib/bearssl   BearSSL（third_party/bearssl。無改造）のうち lib/bearssl/files.txt のソースと、ヘッダー、
#                  LICENSE.txt、Monocs 用の compile_flags.txt（lib/bearssl/）
#   /usr/lib/tls       TLS でつなぐ薄い層（lib/tls/。monocs_tls.h）
#   /usr/lib/inflate   gzip・zlib の展開（lib/inflate/。monocs_inflate.h。自作）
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
#   /usr/lib/curl      libcurl 8.24.0（third_party/curl。無改造。tools/curl/mkcurl.sh。-lcurl）。curl のコマンド
#                      （/usr/bin/curl）は build/curl-bin に作る
#   /usr/lib/ncursesw  ncurses 6.6（third_party/ncurses。無改造）。configure と生成は tools/ncurses/mkncurses.sh。
#                      -lncurses・-ltinfo・-ltinfow も同じもの
# 実機に送る:  sh tools/tls/mklib.sh && python3 tools/uart/nos.py pushdir build/lib /lib
set -eu
cd "$(dirname "$0")/../.."
OUT=build/lib
B=third_party/bearssl
rm -rf "$OUT"
mkdir -p "$OUT/bearssl/inc" "$OUT/bearssl/src" "$OUT/tls" "$OUT/inflate" "$OUT/gpio" "$OUT/i2c" "$OUT/spi" "$OUT/softuart" "$OUT/pwm" "$OUT/qpu" "$OUT/sandbox"
cp "$B"/inc/*.h "$OUT/bearssl/inc/"
cp "$B"/src/*.h "$OUT/bearssl/src/"
cp "$B/LICENSE.txt" lib/bearssl/compile_flags.txt "$OUT/bearssl/"
grep -v '^#' lib/bearssl/files.txt | while read -r f; do
    mkdir -p "$OUT/bearssl/$(dirname "$f")"
    cp "$B/$f" "$OUT/bearssl/$f"
done
cp lib/tls/* "$OUT/tls/"
cp lib/inflate/* "$OUT/inflate/"
cp lib/gpio/* "$OUT/gpio/"
cp lib/i2c/* "$OUT/i2c/"
cp lib/spi/* "$OUT/spi/"
cp lib/softuart/* "$OUT/softuart/"
cp lib/pwm/* "$OUT/pwm/"
cp lib/qpu/* "$OUT/qpu/"
cp -r lib/sandbox/* "$OUT/sandbox/"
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
# libcurl（-lcurl）と curl のコマンド（build/curl-bin。tools/mkimg.sh が /usr/bin/curl に入れる）
sh tools/curl/mkcurl.sh "$OUT/curl" build/curl-bin
# ncurses（-lncursesw。Linux の -lncurses・-ltinfo の名前でも）
sh tools/ncurses/mkncurses.sh "$OUT/ncursesw"
for n in ncurses tinfo tinfow; do
    mkdir -p "$OUT/$n"
    printf -- '-lncursesw\n' > "$OUT/$n/compile_flags.txt"
    printf '// -l%s は -lncursesw と同じ（/usr/lib/ncursesw。2026-12-04）\n' "$n" > "$OUT/$n/$n.c"
done
# サンドボックスの中の curses: OS のものを書き換えずに写す（頼り先の OS の関数は lib/sandbox/kernel_shim.c が代わる）
mkdir -p "$OUT/sandbox/curses" "$OUT/sandbox/api/include" "$OUT/sandbox/libc"
cp os/curses/curses.c os/curses/curses_os.h "$OUT/sandbox/curses/"
cp os/api/include/curses.h "$OUT/sandbox/api/include/"
cp os/libc/wcwidth.c os/libc/wcwidth_table.h "$OUT/sandbox/libc/"
echo "mklib: $OUT（$(find "$OUT" -type f | wc -l) ファイル、$(du -sk "$OUT" | cut -f1) KB）"
