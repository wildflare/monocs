#!/bin/sh
# Monocs の版（uname -r・起動の表示・/etc/os-release）を build/gen/version.h に書く
#   tools/version.sh 出力
# Release のタグ vYYYY.MM.DD（docs/release.md）から: タグのコミットなら 2026.12.11、その後なら
# 2026.12.11+42.g65295e4（タグから 42 コミット先）、手元に未コミットの変更があれば後ろに .dirty。
# git がなければ（ソースの束から作ったとき）unknown。中身が同じなら書き直さない（os/kernel/version.c だけが読む）
set -eu
OUT=$1
V=$(git describe --tags --match 'v[0-9]*' --dirty=.dirty 2>/dev/null || true)
case $V in
"") V=unknown ;;
v*-*-g*)    # v2026.12.11-42-g65295e4[.dirty]
    base=${V%%-*}; rest=${V#*-}; n=${rest%%-*}; h=${rest#*-}
    V="${base#v}+$n.$h" ;;
v*) V=${V#v} ;;
esac
mkdir -p "$(dirname "$OUT")"
NEW="// 生成物（tools/version.sh）。Monocs の版
#define MONOCS_VERSION \"$V\""
if [ ! -f "$OUT" ] || [ "$(cat "$OUT")" != "$NEW" ]; then
    printf '%s\n' "$NEW" > "$OUT"
fi
