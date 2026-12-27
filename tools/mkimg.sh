#!/bin/sh
# build/sdcard/ の中身を入れた SD カードイメージ build/sdcard.img を作る。
# QEMU の SD カードとして使うほか、実機用に Rufus などでそのまま書き込める。
#
# 使い方: tools/mkimg.sh [AUTORUN.c]
#   AUTORUN.c を指定すると、起動時に自動で実行される /autorun.c として入れる
#
# 構成: 64MB（SIZE_MB）、MBR、1 MiB 目から FAT32 のパーティション 1 つ
# （QEMU の SD カードは、容量が 2 のべき乗である必要がある）
# APPS=DIR を付けると、DIR/root（tools/port/apps.sh が作る vim・nano など）も /root に入れる
set -eu

IMG=build/sdcard.img
SIZE_MB=${SIZE_MB:-64}
APPS=${APPS:-}
PART_START=2048     # セクタ（1 MiB）

if [ ! -d build/sdcard ]; then
    echo "mkimg: build/sdcard/ がありません。先に make sdcard を実行してください" >&2
    exit 1
fi

rm -f "$IMG"
truncate -s ${SIZE_MB}M "$IMG"
echo "start=$PART_START, type=c" | /usr/sbin/sfdisk --quiet "$IMG"
/usr/sbin/mkfs.vfat -F 32 -n MONOCS --offset $PART_START "$IMG" \
    $(( (SIZE_MB * 1024 * 1024 / 512 - PART_START) / 2 )) >/dev/null

PART="$IMG@@$((PART_START * 512))"
mcopy -s -i "$PART" build/sdcard/* ::/
# ファームウェアがルートから読むものは隠す（ls に出さない。-a で見える）。隠し属性でも起動することは実機で確かめた。
# config.txt は人が直すことがあるので見せておく
mattrib -i "$PART" +h ::/bootcode.bin ::/start.elf ::/fixup.dat
# フォルダの構成（2026-11-19。Linux の FHS をもとに、ソースのまま動かす Monocs に合わせた）:
#   /usr は Monocs に付いてくるもの（更新で入れ替わる）: /usr/bin コマンド・/usr/sbin サービス（どちらもソース）、
#   /usr/lib ライブラリ（-l名前）・firmware・slimcc のヘッダー、/usr/include ヘッダー、/usr/share/samples サンプル、
#   /usr/src/kernel カーネルのソース（セルフホスト）。/root はホーム（自分のもの）: /root/apps 自分のアプリ（ソース。
#   PATH の先頭）。/etc 設定、/tmp 作業用、/var ログ・キャッシュ
mmd -i "$PART" ::/root ::/root/apps ::/tmp ::/var ::/usr/bin ::/usr/sbin ::/usr/src   # /usr/share は build/sdcard（ライセンス）から

# コンパイル時に読むヘッダー（/usr/lib/slimcc/include と /usr/include。集めるのは tools/port/sysroot.sh）
sh tools/port/sysroot.sh
mmd -i "$PART" ::/usr/lib/slimcc
mcopy -s -i "$PART" build/monocs-root/usr/lib/slimcc/include ::/usr/lib/slimcc/
mcopy -s -o -i "$PART" build/monocs-root/usr/include ::/usr/

# サンプルプログラム
mcopy -s -i "$PART" samples ::/usr/share/
# 説明書（mdv /usr/share/doc/monocs/manual/README.md で読む。フォルダの形はリポジトリの docs/ と同じ）
mmd -i "$PART" ::/usr/share/doc ::/usr/share/doc/monocs
mcopy -s -i "$PART" docs/manual docs/tutorial docs/en docs/programming-guide.md docs/qpu.md docs/timing.md ::/usr/share/doc/monocs/

# 付いてくるコマンド（/usr/bin）とサービス（/usr/sbin）は、ソースのまま置く（名前で打てばその場でコンパイルして
# 動く。2 回目からはキャッシュ。2026-11-19 にソースのままに戻した）。フォルダのもの（curl、sshd など）はフォルダごと
mcopy -i "$PART" bin/*.c bin/*.h ::/usr/bin/
for d in bin/*/; do
    mcopy -s -i "$PART" "${d%/}" ::/usr/bin/
done
# 共有のライブラリと、curl・tcpdump のコマンドを build/ に集める（下で写す）
sh tools/tls/mklib.sh > /dev/null
# curl（本物の curl 8.24.0。third_party/curl。tools/curl/mkcurl.sh が tools/tls/mklib.sh の中で build/curl-bin に作る）
mmd -i "$PART" ::/usr/bin/curl
mcopy -s -i "$PART" build/curl-bin/* ::/usr/bin/curl/
# tcpdump（本物の tcpdump 4.99.7。third_party/tcpdump。tools/tcpdump/mktcpdump.sh が mklib.sh の中で作る）
mmd -i "$PART" ::/usr/bin/tcpdump
mcopy -s -i "$PART" build/tcpdump-bin/* ::/usr/bin/tcpdump/
# awk（The One True Awk。third_party/awk の文法から作ったものと一緒に、フォルダ /usr/bin/awk。tools/awk/mkawk.sh）
sh tools/awk/mkawk.sh build/awk
mcopy -s -i "$PART" build/awk ::/usr/bin/
# grep（FreeBSD のもの。third_party/grep。tools/grep/mkgrep.sh）
sh tools/grep/mkgrep.sh build/grep
mcopy -s -i "$PART" build/grep ::/usr/bin/
# jq（third_party/jq と oniguruma。tools/jq/mkjq.sh）
sh tools/jq/mkjq.sh build/jq
mcopy -s -i "$PART" build/jq ::/usr/bin/
# エディタ mi（作者の別のプロジェクト、MIT）。ソースのフォルダ MI_SRC の .c・.h・Makefile・LICENSE を /usr/bin/mi に入れる。
# なければ入れない（イメージはできる）
MI_SRC=${MI_SRC:-$HOME/dev/tools/miniedit-public}
if [ -f "$MI_SRC/Makefile" ] && [ -f "$MI_SRC/LICENSE" ]; then
    rm -rf build/mi && mkdir -p build/mi
    cp "$MI_SRC"/Makefile "$MI_SRC"/LICENSE "$MI_SRC"/*.c "$MI_SRC"/*.h build/mi/
    rm -f build/mi/test_*.c
    mcopy -s -i "$PART" build/mi ::/usr/bin/
else
    echo "mkimg: mi のソースか LICENSE（$MI_SRC）がないので、mi は入れません" >&2
fi
mcopy -i "$PART" services/*.c ::/usr/sbin/
for d in services/*/; do
    mcopy -s -i "$PART" "${d%/}" ::/usr/sbin/
done
# 共有のライブラリ: TLS（/usr/lib/tls）と、その中身の BearSSL（/usr/lib/bearssl。tools/tls/mklib.sh が集める）
mcopy -s -i "$PART" build/lib/bearssl build/lib/tls build/lib/inflate build/lib/iconv build/lib/gpio build/lib/i2c build/lib/spi build/lib/softuart build/lib/pwm build/lib/qpu build/lib/event build/lib/event_core build/lib/event_extra build/lib/event_pthreads build/lib/ncursesw build/lib/ncurses build/lib/tinfo build/lib/tinfow build/lib/mbedtls build/lib/mbedx509 build/lib/mbedcrypto build/lib/z build/lib/nghttp2 build/lib/lzma build/lib/xzcli build/lib/zstd build/lib/zstdcli build/lib/md4c build/lib/stb_image build/lib/raylib build/lib/curl build/lib/pcap ::/usr/lib/
# TLS が相手を確かめるための認証局の証明書（Linux と同じ場所。このイメージを作る機械のものを写す。
# Debian の ca-certificates（Mozilla の一覧）。なければ入れない: https は使えない）
mmd -i "$PART" ::/etc 2>/dev/null || true
if [ -f /etc/ssl/certs/ca-certificates.crt ]; then
    mmd -i "$PART" ::/etc/ssl ::/etc/ssl/certs
    mcopy -i "$PART" /etc/ssl/certs/ca-certificates.crt ::/etc/ssl/certs/
fi

# サービス（裏で動くプログラム。os/kernel/svc.c）と、起動時に始めるものの一覧
mcopy -i "$PART" services/services.txt ::/etc/services.txt

# 付けて配る Linux のアプリ（ソースのまま /root/apps に。runtime などは /root/.local）
if [ -n "$APPS" ]; then
    for d in "$APPS"/root/apps/*/; do
        mcopy -s -i "$PART" "${d%/}" ::/root/apps/
    done
    for f in "$APPS"/root/apps/*.c; do
        [ -f "$f" ] && mcopy -i "$PART" "$f" ::/root/apps/
    done
    [ -d "$APPS"/root/postty ] && mcopy -s -i "$PART" "$APPS"/root/postty ::/root/
    [ -d "$APPS"/root/.local ] && mcopy -s -i "$PART" "$APPS"/root/.local ::/root/
fi

# 起動時に動かすプログラム（実機の確かめ用）
if [ $# -ge 1 ]; then
    mcopy -i "$PART" "$1" ::/autorun.c
    echo "mkimg: $1 を /autorun.c として入れました"
fi

echo "mkimg: $IMG を作りました"
mdir -i "$PART" ::/
