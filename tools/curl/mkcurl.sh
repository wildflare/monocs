#!/bin/sh
# curl（third_party/curl。8.24.0、無改造。MIT 型の curl ライセンス）から、SD カードの /usr/lib/curl（libcurl、-lcurl）と
# /usr/bin/curl（curl のコマンド。フォルダのアプリ）を作る（2026-12-13。それまでの自作の小さな curl の代わり）。
#   1. Pi 5 で configure を cross として流す（tools/port/monocs-cc = Monocs のヘッダーの slimcc。TLS は mbedTLS
#      = /usr/lib/mbedtls、圧縮の展開は zlib = /usr/lib/z、HTTP/2 は nghttp2 = /usr/lib/nghttp2）。IPv6・HTTP/3・brotli・zstd・IDN・PSL・LDAP・AF_UNIX はなし。名前解決はスレッド）。
#      make で、足りない関数がないこと（つながること）も確かめる。結果は build/curl-gen に覚え、third_party/curl・
#      api.def・monocs-cc・mbedTLS の設定・このスクリプトが同じなら作り直さない
#   2. LIBOUT（/usr/lib/curl）: 上に公開のヘッダー curl/*.h、src/ に libcurl の .c（lib/Makefile の libcurl_la_SOURCES。
#      フォルダの形のまま）と中だけのヘッダー、configure の curl_config.h、COPYING、compile_flags.txt（-lmbedtls -lz -lnghttp2）
#   3. BINOUT（/usr/bin/curl）: curl のコマンドの .c（src/Makefile の curl_SOURCES）・.h、compile_flags.txt（-lcurl。
#      libcurl の中のヘッダーも読むので -I/usr/lib/curl/src）
# 使い方: sh tools/curl/mkcurl.sh LIBOUT BINOUT（tools/tls/mklib.sh から。build/lib/mbedtls を先に作る）
set -e
LIBOUT=$1 BINOUT=$2
[ -n "$LIBOUT" ] && [ -n "$BINOUT" ] || { echo "usage: $0 LIBOUT BINOUT" >&2; exit 2; }
cd "$(dirname "$0")/../.."
R=$(pwd)
SRC=third_party/curl
G=build/curl-gen
[ -f "$SRC/configure.ac" ] || { echo "$0: $SRC がない（git submodule update --init third_party/curl）" >&2; exit 1; }
[ -d build/lib/mbedtls ] && [ -d build/lib/z ] && [ -d build/lib/nghttp2 ] || { echo "$0: build/lib/mbedtls・z・nghttp2 がない（tools/tls/mklib.sh から呼ぶ）" >&2; exit 1; }
[ -d build/monocs-root/usr/include ] || sh tools/port/sysroot.sh

KEY=$( (git -C "$SRC" rev-parse HEAD 2>/dev/null || echo none; cat os/api/api.def tools/curl/mkcurl.sh tools/port/monocs-cc lib/mbedtls/* lib/z/* lib/nghttp2/*; git -C third_party/zlib rev-parse HEAD 2>/dev/null; git -C third_party/nghttp2 rev-parse HEAD 2>/dev/null) | sha256sum | cut -c1-16)
if [ "$(cat "$G/stamp" 2>/dev/null)" != "$KEY" ]; then
    rm -rf "$G"
    mkdir -p "$G"
    (cd "$SRC" && git archive --format=tar HEAD) | tar xf - -C "$G"
    # 版の番号と日付を、配布物（curl-8.24.0.tar.gz）と同じに（scripts/maketgz の only。git のままでは 8.24.0-DEV）。
    # 版はタグ（curl-8_24_0）から、日付はタグのコミットの日時から
    TAG=$(git -C "$SRC" describe --tags --exact-match HEAD 2>/dev/null || true)
    case "$TAG" in
    curl-*) (cd "$G" && SOURCE_DATE_EPOCH=$(git -C "$R/$SRC" log -1 --format=%ct HEAD) \
              sh scripts/maketgz "$(echo "${TAG#curl-}" | tr _ .)" only > maketgz.log 2>&1) ||
              { echo "$0: maketgz failed ($G/maketgz.log)" >&2; exit 1; } ;;
    esac
    (cd "$G" && autoreconf -fi > autoreconf.log 2>&1) || { echo "$0: autoreconf failed ($G/autoreconf.log)" >&2; exit 1; }
    (cd "$G" && ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu \
        CC="$R/tools/port/monocs-cc" CFLAGS="-std=gnu17" CPPFLAGS="-D_GNU_SOURCE -I$R/build/lib/mbedtls -I$R/build/lib/z -I$R/build/lib/nghttp2 -DNGHTTP2_STATICLIB" LIBS="-lmbedtls" \
        --prefix=/usr --disable-shared --enable-static --with-mbedtls --with-zlib --without-brotli --without-zstd \
        --without-libpsl --without-libidn2 --with-nghttp2 --without-libssh2 --without-libssh --disable-ipv6 \
        --disable-ldap --disable-ldaps --disable-unix-sockets --disable-docs --disable-manual \
        --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt --without-ca-path > configure.log 2>&1) ||
        { echo "$0: configure failed ($G/configure.log)" >&2; exit 1; }
    make -C "$G" -j4 > "$G/make.log" 2>&1 ||
        { echo "$0: make failed ($G/make.log)" >&2; grep -E "error|undefined" "$G/make.log" | head >&2; exit 1; }
    echo "$KEY" > "$G/stamp"
fi

srcs() {    # $1: フォルダ、$2: 変数の名前
    make -s -C "$G/$1" -f - print <<MK
include Makefile
print:
	@echo \$($2)
MK
}

rm -rf "$LIBOUT" "$BINOUT"
mkdir -p "$LIBOUT/curl" "$LIBOUT/src" "$BINOUT"
cp "$G"/include/curl/*.h "$LIBOUT/curl/"
for f in $(srcs lib libcurl_la_SOURCES); do
    mkdir -p "$LIBOUT/src/$(dirname "$f")"
    cp "$G/lib/$f" "$LIBOUT/src/$f"
done
cp "$G/lib/curl_config.h" "$LIBOUT/src/"
cp "$G/COPYING" "$LIBOUT/"
cat > "$LIBOUT/compile_flags.txt" <<'F'
-std=gnu17
-DHAVE_CONFIG_H
-DBUILDING_LIBCURL
-DCURL_STATICLIB
-DNGHTTP2_STATICLIB
-D_GNU_SOURCE
-I.
-Isrc
-lmbedtls
-lz
-lnghttp2
F
for f in $(srcs src curl_SOURCES); do
    mkdir -p "$BINOUT/$(dirname "$f")"
    cp "$G/src/$f" "$BINOUT/$f"
done
cp "$G/COPYING" "$BINOUT/"
cat > "$BINOUT/compile_flags.txt" <<'F'
-std=gnu17
-DHAVE_CONFIG_H
-DCURL_STATICLIB
-D_GNU_SOURCE
-I.
-I/usr/lib/curl/src
-lcurl
F
echo "$LIBOUT: $(find "$LIBOUT" -name '*.c' | wc -l) .c files, $BINOUT: $(find "$BINOUT" -name '*.c' | wc -l) .c files"
