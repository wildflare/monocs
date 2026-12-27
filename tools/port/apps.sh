#!/bin/sh
# Monocs で動く Linux のアプリを、ソースのまま SD カードの /root に入れる形にそろえる（2026-12-04。Release の
# アプリ入りのイメージ用。どれもリポジトリには入れない: 取ってきて確かめ、build/apps/root に集める）。
#   /root/apps/vim    vim 9.2.1373（Vim のライセンス）。configure は Pi 5 で cross として流す（tools/port/monocs-cc）
#                     runtime は /root/.local/share/vim/vim92（テスト・アイコン・翻訳は除く）
#   /root/apps/nano   GNU nano 9.3（GPLv3。tools/port/nano.sh）
#   /root/apps/lua    Lua 5.4.9（MIT）。src をそのまま。作り方は make posix（.monocs-make）
#   /root/apps/sqlite3  SQLite 3.54.1 の amalgamation（パブリックドメイン）
#   /root/apps/qjs    QuickJS e585640f（MIT）。repl.c は Pi 5 で qjsc が作る
#   /root/apps/micropython  MicroPython 1.29.0（MIT。tools/port/micropython.sh）
#   /root/postty      ブラウザの端末 postty（作者の別のプロジェクト、MIT。POSTTY_SRC。始めるのは使う人が svc start）
#   /root/apps/fd・mi 作者の別のプロジェクト（FD_SRC・MI_SRC。LICENSE があるときだけ入れる）
# 取ってきたものは、作者が公開しているハッシュ・署名か、git の版のハッシュで確かめる（下の SHA256 は 2026-12-04 に
# 公式のページ・GitHub の API と照らした値）。
# 使い方: [APPS='nano vim …'] sh tools/port/apps.sh [OUTDIR]（既定 build/apps。APPS は lua sqlite3 qjs vim nano micropython fd mi postty
#   から選ぶ。既定は micropython・postty のほか全部。Release のイメージは nano・micropython・fd・postty: make sdimage-release）。前に make sdimage（build/lib・build/monocs-root）
set -e
cd "$(dirname "$0")/../.."
R=$(pwd)
OUT=${1:-build/apps}
W=build/port
DL=$W/dl
mkdir -p "$DL" "$W/src"

fetch() {   # fetch URL FILE SHA256（SHA256 が空なら確かめない）
    [ -f "$DL/$2" ] || curl -sfL -o "$DL/$2" "$1" || { echo "$0: cannot fetch $1" >&2; exit 1; }
    if [ -n "$3" ]; then
        echo "$3  $DL/$2" | sha256sum -c --quiet - || { echo "$0: $2 does not match its hash" >&2; exit 1; }
    fi
}

rm -rf "$OUT"
A=$OUT/root/apps
mkdir -p "$A"

# --- Lua ---------------------------------------------------------------------------------------------
app_lua() {
fetch https://www.lua.org/ftp/lua-5.4.9.tar.gz lua-5.4.9.tar.gz \
    2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
rm -rf "$W/src/lua-5.4.9" && tar xzf "$DL/lua-5.4.9.tar.gz" -C "$W/src"
mkdir -p "$A/lua"
cp "$W/src/lua-5.4.9/src/"* "$A/lua/"
cp "$W/src/lua-5.4.9/README" "$A/lua/README"
# ライセンスの文は lua.h の終わりにある
sed -n '/^\* Copyright (C)/,/^\*\*\*\*\*/p' "$A/lua/lua.h" | sed 's/^\* \{0,1\}//; /^\*\*\*\*/d' > "$A/lua/LICENSE"
[ -s "$A/lua/LICENSE" ] || { echo "$0: no license text in lua.h" >&2; exit 1; }
echo posix > "$A/lua/.monocs-make"     # make posix（io.popen・os.tmpname なども使える）
}

# --- SQLite ------------------------------------------------------------------------------------------
app_sqlite3() {
# sqlite.org のダウンロードのページは SHA3-256 を載せている
fetch https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip sqlite-amalgamation-3540100.zip ""
h=$(openssl dgst -sha3-256 -r "$DL/sqlite-amalgamation-3540100.zip" | cut -d' ' -f1)
[ "$h" = 92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30 ] ||
    { echo "$0: sqlite-amalgamation-3540100.zip does not match its hash" >&2; exit 1; }
mkdir -p "$A/sqlite3"
unzip -q -j -o "$DL/sqlite-amalgamation-3540100.zip" -d "$A/sqlite3"
}

# --- QuickJS -----------------------------------------------------------------------------------------
app_qjs() {
fetch https://github.com/bellard/quickjs/archive/e585640ffa2cf88ce7c2d587583c6fe15928ec2f.tar.gz quickjs-e585640f.tar.gz \
    56d9d9d7e206ea77a1a0badc560536e455d50639db6c0cc6e6ca8a8c5a12d47f
Q=$W/src/quickjs-e585640ffa2cf88ce7c2d587583c6fe15928ec2f
rm -rf "$Q" && tar xzf "$DL/quickjs-e585640f.tar.gz" -C "$W/src"
make -s -C "$Q" -j4 repl.c > "$W/quickjs-make.log" 2>&1 || { echo "$0: QuickJS repl.c failed ($W/quickjs-make.log)" >&2; exit 1; }
mkdir -p "$A/qjs"
(cd "$Q" && cp -r Makefile VERSION LICENSE readme.txt *.c *.h compat intl temporal "$R/$A/qjs/")
rm -f "$A/qjs/run-test262.c" "$A/qjs/unicode_gen.c" "$A/qjs/unicode_gen_def.h"
}

# --- vim ---------------------------------------------------------------------------------------------
app_vim() {
V=9.2.1373
fetch https://github.com/vim/vim/archive/refs/tags/v$V.tar.gz vim-$V.tar.gz \
    1530e7f53811c5c1000410b6f9831d15a3f1e258d6dc4fbd7ab3dca344fb541f
S=$W/src/vim-$V
rm -rf "$S" && tar xzf "$DL/vim-$V.tar.gz" -C "$W/src"
B=$W/vim-build
rm -rf "$B" && mkdir -p "$B" && cp -a "$S/src/." "$B/"
# USE_SYSTEM: :! を system() で。_XOPEN_SOURCE・_DEFAULT_SOURCE は vim.h が __linux__ のときにすることと同じ。
# -include sys/wait.h は、USE_SYSTEM のとき sys/wait.h を読まずに waitpid を使う vim の不具合の回避
(cd "$B" && CC="$R/tools/port/monocs-cc" \
    CFLAGS="-O2 -DUSE_SYSTEM -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE -include sys/wait.h" \
    vim_cv_terminfo=yes vim_cv_tgetent=zero vim_cv_toupper_broken=no vim_cv_getcwd_broken=no \
    vim_cv_stat_ignores_slash=no vim_cv_memmove_handles_overlap=yes vim_cv_timer_create=no vim_cv_timer_create_works=no \
    ./configure --host=aarch64-none-elf --build=aarch64-unknown-linux-gnu --prefix=/root/.local \
    --with-features=huge --with-tlib=termcap --disable-gui --without-x --disable-channel --disable-terminal \
    --disable-netbeans --disable-cscope --disable-nls --disable-xsmp --disable-xsmp-interact --disable-libsodium \
    --disable-canberra --disable-gpm --disable-sysmouse --disable-selinux --disable-smack --disable-acl \
    > configure.log 2>&1) || { echo "$0: vim configure failed ($B/configure.log)" >&2; exit 1; }
make -C "$B" -j4 > "$B/make.log" 2>&1 || { echo "$0: vim make failed ($B/make.log)" >&2; grep -E "error|undefined" "$B/make.log" | head >&2; exit 1; }
mkdir -p "$A/vim"
(cd "$B" && cp Makefile *.c *.h "$R/$A/vim/" && cp -r proto xdiff "$R/$A/vim/")
mkdir -p "$A/vim/auto"
cp "$B/auto/config.h" "$B/auto/config.mk" "$B/auto/osdef.h" "$B/auto/pathdef.c" "$A/vim/auto/"
# Monocs の上の名前に（Pi 5 のパス・ユーザー名・機械の名前を残さない）
sed -i "s|$R/tools/port/monocs-cc|cc|g" "$A/vim/auto/config.mk" "$A/vim/auto/pathdef.c"
sed -i 's|compiled_user = (char_u \*)"[^"]*"|compiled_user = (char_u *)"root"|; s|compiled_sys = (char_u \*)"[^"]*"|compiled_sys = (char_u *)"monocs"|' \
    "$A/vim/auto/pathdef.c"
if grep -rq "$R\|$(hostname)" "$A/vim/auto"; then echo "$0: host-specific text is left in $A/vim/auto" >&2; exit 1; fi
cp "$S/LICENSE" "$S/README.md" "$A/vim/"
RT=$OUT/root/.local/share/vim/vim92
mkdir -p "$RT"
(cd "$S/runtime" && find . -type f -not -path '*/testdir/*' -not -path './icons/*' -not -path './bitmaps/*' \
    -not -path './lang/*' -not -name '*.desktop' -not -name '*.png' -not -name '*.svg' -not -name '*.xpm' -not -name '*.ico') |
    (cd "$S/runtime" && cpio -pdm --quiet "$R/$RT")
}

# --- nano --------------------------------------------------------------------------------------------
app_nano() {
sh tools/port/nano.sh "$A/nano" > /dev/null
}

# --- MicroPython -------------------------------------------------------------------------------------
app_micropython() {
sh tools/port/micropython.sh "$A/micropython" > /dev/null
}

# --- fd・mi（作者の別のプロジェクト。MIT）----------------------------------------------------------
# git が管理しているファイル（.claude・CLAUDE.md は除く）。LICENSE がなければ入れない。
# Release のイメージは fd だけ（mi は mkimg.sh が /usr/bin/mi に入れる）
own() {   # own NAME DIR
    if [ -f "$2/Makefile" ] && [ -f "$2/LICENSE" ] && git -C "$2" ls-files --error-unmatch LICENSE > /dev/null 2>&1; then
        mkdir -p "$A/$1"
        (cd "$2" && git ls-files -z) | (cd "$2" && xargs -0 cp --parents -t "$R/$A/$1")
        rm -rf "$A/$1/.claude" "$A/$1/CLAUDE.md"
    else
        echo "$0: $1 ($2) has no Makefile or committed LICENSE; not included" >&2
    fi
}
app_fd() { own fd "${FD_SRC:-$HOME/dev/tools/filedeck-public}"; }
app_mi() { own mi "${MI_SRC:-$HOME/dev/tools/miniedit-public}"; }
# ブラウザの端末 postty: 動かすのに要るものだけを /root/postty に。ページ（build/page.h）はここで作っておき、使う人は
# passwd と svc start だけでよいようにする。,files（ファイルのパネルを開くコマンド）は /root/apps に
app_postty() {
    P=${POSTTY_SRC:-$HOME/dev/tools/postty-public}
    if [ -f "$P/LICENSE" ] && [ -f "$P/src/shell_monocs.c" ]; then
        mkdir -p "$OUT/root/postty/tools"
        (cd "$P" && git archive HEAD LICENSE README.md README.ja.md Makefile src web tools/page.sh tools/bundle.awk tools/,files.c) |
            tar x -C "$OUT/root/postty"
        (cd "$OUT/root/postty" && sh tools/page.sh) && rm -f "$OUT/root/postty/build/page.html"
        cp "$OUT/root/postty/tools/,files.c" "$A/"
    else
        echo "$0: postty ($P) not found; not included" >&2
    fi
}
app_own() { app_fd; app_mi; }

for app in ${APPS:-lua sqlite3 qjs vim nano fd mi}; do app_$app; done

echo "$OUT: $(find "$OUT" -type f | wc -l) files, $(du -sh "$OUT" | cut -f1)"
ls "$A"
