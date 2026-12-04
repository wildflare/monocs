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
