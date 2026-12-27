#!/bin/sh
# DOOM を端末（ssh）で動かすフォルダを作る（2026-12-27）。どれもリポジトリには入れない:
#   doomgeneric（id Software の DOOM のソースから。GPLv2。決めた版を取ってくる）
#   Freedoom 0.13.0 のゲームデータ freedoom1.wad（BSD 3 条項。作者の CHECKSUM と同じハッシュ）
# つなぐ部分は tools/port/doom/（dg_doom.c: 時計・音・WAD 探し、dg_term.c: 絵とキー）と、raylib の端末の部品
# （lib/raylib/termscreen.c・termsixel.c・termkeys.c と tools/port/gameterm）。Linux でも同じソースで動く。
#   sh tools/port/doom.sh [OUT]   （既定 build/port/doom-monocs。実機へは nos.py pushdir OUT /root/apps/doom）
#   LINUX=1 なら、比べる用の Linux 版 build/port/doom-linux も作る
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-build/port/doom-monocs}; W=build/port; export LC_ALL=C.UTF-8
COMMIT=e257a09527062bfb986b6e5e0780839b6cbd5b71
S=$W/src/doomgeneric
[ -d "$S" ] || git clone -q https://github.com/ozkl/doomgeneric "$S"
git -C "$S" cat-file -e $COMMIT 2>/dev/null || git -C "$S" fetch -q origin $COMMIT
F=$W/dl/freedoom/freedoom-0.13.0.zip
mkdir -p "$W/dl/freedoom"
[ -f "$F" ] || curl -sfL -o "$F" https://github.com/freedoom/freedoom/releases/download/v0.13.0/freedoom-0.13.0.zip
echo "3f9b264f3e3ce503b4fb7f6bdcb1f419d93c7b546f4df3e874dd878db9688f59  $F" | sha256sum -c --quiet -

rm -rf "$OUT"; mkdir -p "$OUT"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
git -C "$S" archive $COMMIT LICENSE README.md doomgeneric | tar x -C "$T"
cp "$T/LICENSE" "$OUT/"; cp "$T"/doomgeneric/*.h "$OUT/"
for f in "$T"/doomgeneric/*.c; do       # ほかの機械につなぐ部分・SDL の音は使わない
    case ${f##*/} in doomgeneric_*|i_sdl*|i_allegro*|mus2mid.c) ;; *) cp "$f" "$OUT/";; esac
done
cp tools/port/doom/*.[ch] tools/port/gameterm/*.[ch] lib/raylib/termscreen.c lib/raylib/termsixel.c lib/raylib/termkeys.c lib/raylib/termscreen.h lib/raylib/termscreen_int.h "$OUT/"
: > "$OUT/SDL_mixer.h"                  # i_sound.c が、音を使うときに読む
# 誤りの文は、端末を元に戻してから出す
python3 - "$OUT/i_system.c" <<'P'
import sys
p = sys.argv[1]; s = open(p, encoding="utf-8", errors="surrogateescape").read()
def sub(a, b):
    global s
    assert s.count(a) == 1, a
    s = s.replace(a, b)
sub("    // Message first.\n", "    extern void DG_Restore(void);\n    DG_Restore();\n    // Message first.\n")
open(p, "w", encoding="utf-8", errors="surrogateescape").write(s)
P
# 撃つ向きは、マウスの矢印の場所（dg_doom.c の dgd_aim）
python3 - "$OUT/p_user.c" <<'P'
import sys
p = sys.argv[1]; s = open(p, encoding="latin-1", newline="").read()
a = "    // cycle psprites\n    P_MovePsprites (player);"
a = a if a in s else a.replace("\n", "\r\n")
assert s.count(a) == 1
s = s.replace(a, "    { extern angle_t dgd_aim (player_t *); angle_t aim = dgd_aim (player);\n    player->mo->angle += aim;\n    P_MovePsprites (player);\n    player->mo->angle -= aim; }")
open(p, "w", encoding="latin-1", newline="").write(s)
P
printf '%s\n' -std=gnu11 -DNORMALUNIX -DLINUX -D_DEFAULT_SOURCE -DFEATURE_SOUND -DCMAP256 -DDOOMGENERIC_RESX=320 \
    -DDOOMGENERIC_RESY=200 -fopenmp -I. > "$OUT/compile_flags.txt"
unzip -p "$F" freedoom-0.13.0/freedoom1.wad > "$OUT/freedoom1.wad"
unzip -p "$F" freedoom-0.13.0/COPYING.txt > "$OUT/COPYING.freedoom.txt"
[ -z "$LINUX" ] || gcc -w -O2 $(tr '\n' ' ' < "$OUT/compile_flags.txt") -I"$OUT" -o build/port/doom-linux "$OUT"/*.c -lm
echo "$OUT: $(ls "$OUT"/*.c | wc -l) .c files, $(du -sh "$OUT" | cut -f1)"
