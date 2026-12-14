#!/bin/sh
# Monocs の版（uname -r・起動の表示・/etc/os-release）を build/gen/version.h に書く
#   tools/version.sh 出力
# 版は 0.x.y（セマンティック バージョニング。決まりは docs/release.md）で、Release のタグ vX.Y.Z から決める:
# タグのコミットなら 0.4.0、その後なら 0.4.0+42.g65295e4（タグから 42 コミット先）、手元に未コミットの変更が
# あれば後ろに .dirty。2026-12-15 より前の日付のタグ（v2026.11.29 など）は、順に 0.1.0・0.2.0・0.3.0 と読み替える
# （公開したタグは書き換えない）。git がなければ（ソースの束から作ったとき）unknown。
# 中身が同じなら書き直さない（os/kernel/version.c だけが読む）
set -eu
OUT=$1
V=$(git describe --tags --match 'v[0-9]*' --dirty=.dirty 2>/dev/null || true)
semver() {
    case $1 in
    v2026.11.29) echo 0.1.0 ;;
    v2026.12.04) echo 0.2.0 ;;
    v2026.12.11) echo 0.3.0 ;;
    *) echo "${1#v}" ;;
    esac
}
case $V in
"") V=unknown ;;
v*-*-g*)    # v0.4.0-42-g65295e4[.dirty]
    tag=${V%-*-g*}; rest=${V#"$tag"-}; n=${rest%%-*}; h=${rest#*-}
    V="$(semver "$tag")+$n.$h" ;;
v*.dirty) V="$(semver "${V%.dirty}").dirty" ;;
v*) V=$(semver "$V") ;;
esac
mkdir -p "$(dirname "$OUT")"
NEW="// 生成物（tools/version.sh）。Monocs の版
#define MONOCS_VERSION \"$V\""
if [ ! -f "$OUT" ] || [ "$(cat "$OUT")" != "$NEW" ]; then
    printf '%s\n' "$NEW" > "$OUT"
fi
