#!/bin/sh
# libpcap（third_party/libpcap。1.11.1、無改造。BSD）と tcpdump（third_party/tcpdump。4.99.7、無改造。BSD）から、
# SD カードの /usr/lib/pcap（-lpcap）と /usr/bin/tcpdump（フォルダのアプリ）を作る（2026-12-24）。
#   1. Pi 5 で configure を cross として流す（tools/port/monocs-cc = Monocs のヘッダーの slimcc）。libpcap は
#      --with-pcap=null にして、機種ごとの部分 pcap-null.c の代わりに lib/pcap/pcap-monocs.c（カーネルの写し
#      monocs_capture_* から受ける）をつなぐ。フィルターの式の読み取り（grammar.y・scanner.l）は、ここで Pi 5 の bison・flex
#      が C にする。make で、足りない関数がないこと（つながること）も確かめる。結果は build/tcpdump-gen に覚え、元の版・
#      api.def・monocs-cc・lib/pcap・このスクリプトが同じなら作り直さない
#   2. LIBOUT（/usr/lib/pcap）: 上に公開のヘッダー pcap.h・pcap/、src/ に .c と中だけのヘッダー、LICENSE
#   3. BINOUT（/usr/bin/tcpdump）: tcpdump の .c・.h、LICENSE
# 使い方: sh tools/tcpdump/mktcpdump.sh LIBOUT BINOUT（tools/tls/mklib.sh から）
set -e
LIBOUT=$1 BINOUT=$2
[ -n "$LIBOUT" ] && [ -n "$BINOUT" ] || { echo "usage: $0 LIBOUT BINOUT" >&2; exit 2; }
cd "$(dirname "$0")/../.."
R=$(pwd)
G=$R/build/tcpdump-gen
for m in libpcap tcpdump; do
    [ -f "third_party/$m/configure.ac" ] || { echo "$0: third_party/$m がない（git submodule update --init third_party/$m）" >&2; exit 1; }
done
[ -f build/monocs-root/usr/include/monocs_capture.h ] || sh tools/port/sysroot.sh

KEY=$( (git -C third_party/libpcap rev-parse HEAD; git -C third_party/tcpdump rev-parse HEAD
        cat os/api/api.def os/api/include/monocs_capture.h tools/tcpdump/mktcpdump.sh tools/port/monocs-cc lib/pcap/*) | sha256sum | cut -c1-16)
fail() { echo "$0: $1" >&2; grep -E "error|undefined" "$2" | head >&2; exit 1; }
if [ "$(cat "$G/stamp" 2>/dev/null)" != "$KEY" ]; then
    command -v bison > /dev/null && command -v flex > /dev/null || { echo "$0: bison と flex が要る（sudo apt install bison flex）" >&2; exit 1; }
    rm -rf "$G"
    mkdir -p "$G/libpcap" "$G/tcpdump"
    for m in libpcap tcpdump; do
        (cd "third_party/$m" && git archive --format=tar HEAD) | tar xf - -C "$G/$m"
        (cd "$G/$m" && sh ./autogen.sh > autogen.log 2>&1) || fail "$m の autogen.sh が失敗（$G/$m/autogen.log）" "$G/$m/autogen.log"
    done
    export CC="$R/tools/port/monocs-cc" CFLAGS="-std=gnu17" CPPFLAGS="-D_GNU_SOURCE"
    (cd "$G/libpcap" && ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu --prefix=/usr \
        --with-pcap=null --disable-shared --disable-usb --disable-netmap --disable-bluetooth --disable-dbus --disable-rdma \
        --without-libnl --without-dag --without-snf > configure.log 2>&1) || fail "libpcap の configure が失敗" "$G/libpcap/configure.log"
    cp lib/pcap/pcap-monocs.c "$G/libpcap/pcap-null.c"      # 写しの中で置き換える（third_party は変えない）
    make -C "$G/libpcap" -j4 libpcap.a > "$G/libpcap/make.log" 2>&1 || fail "libpcap の make が失敗" "$G/libpcap/make.log"
    (cd "$G/tcpdump" && ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu --prefix=/usr \
        --without-crypto --without-cap-ng --without-smi > configure.log 2>&1) || fail "tcpdump の configure が失敗" "$G/tcpdump/configure.log"
    make -C "$G/tcpdump" -j4 tcpdump > "$G/tcpdump/make.log" 2>&1 || fail "tcpdump の make が失敗" "$G/tcpdump/make.log"
    echo "$KEY" > "$G/stamp"
fi

# Makefile の変数 $2 の中身（$1 のフォルダで）
var() { (cd "$1" && printf 'include Makefile\nmonocs-print:\n\t@echo $(%s)\n' "$2" | make -s -f - monocs-print); }

rm -rf "$LIBOUT" "$BINOUT"
mkdir -p "$LIBOUT/pcap" "$LIBOUT/src" "$BINOUT"
# libpcap: 公開のヘッダーは上に、.c（使うものだけ）と中だけのヘッダーは src/ に
for h in $(var "$G/libpcap" PUBHDR); do cp "$G/libpcap/$h" "$LIBOUT/$h"; done
for o in $(var "$G/libpcap" OBJ); do
    c=${o%.o}.c
    [ "$c" = pcap-null.c ] && cp lib/pcap/pcap-monocs.c "$LIBOUT/src/" || cp "$G/libpcap/$c" "$LIBOUT/src/"
done
cp "$G"/libpcap/*.h "$LIBOUT/src/"
for h in "$LIBOUT"/*.h; do rm -f "$LIBOUT/src/${h##*/}"; done
cp "$G/libpcap/LICENSE" lib/pcap/compile_flags.txt "$LIBOUT/"
# tcpdump
for o in $(var "$G/tcpdump" OBJ) $(var "$G/tcpdump" LIBNETDISSECT_OBJ); do cp "$G/tcpdump/${o%.o}.c" "$BINOUT/"; done
cp "$G"/tcpdump/*.h "$G/tcpdump/LICENSE" "$BINOUT/"
printf '%s\n' -std=gnu17 -D_GNU_SOURCE -DHAVE_CONFIG_H -I. -lpcap > "$BINOUT/compile_flags.txt"
