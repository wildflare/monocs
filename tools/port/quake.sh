#!/bin/sh
# Quake を端末（ssh）で動かすフォルダを作る（2026-12-28）。どれもリポジトリには入れない:
#   quakegeneric（id Software の WinQuake のソースから。GPLv2。決めた版を取ってくる）
#   LibreQuake v0.09-beta（軽い版）のゲームデータ id1/pak0.pak・pak1.pak（BSD 3 条項。配布元の書いているハッシュと同じか確かめる）
# つなぐ部分は tools/port/quake/q_main.c と、DOOM と共通の tools/port/gameterm、raylib の端末の部品
#   sh tools/port/quake.sh [OUT]   （既定 build/port/quake-monocs。実機へは nos.py pushdir OUT /root/apps/quake）
#   LINUX=1 なら、比べる用の Linux 版 build/port/quake-linux も作る
set -e
cd "$(dirname "$0")/../.."
OUT=${1:-build/port/quake-monocs}; W=build/port; export LC_ALL=C.UTF-8
COMMIT=13052102577c629650cf07a46151a4b6e1b19c3c
S=$W/src/quakegeneric
[ -d "$S" ] || git clone -q https://github.com/erysdren/quakegeneric "$S"
git -C "$S" cat-file -e $COMMIT 2>/dev/null || git -C "$S" fetch -q origin $COMMIT
F=$W/dl/librequake/lite-0.09.zip
mkdir -p "$W/dl/librequake"
[ -f "$F" ] || curl -sfL -o "$F" https://github.com/lavenderdotpet/LibreQuake/releases/download/v0.09-beta/lite.zip
echo "428e736b2f01d953e09a08c60bee975bdc4a0ac2219e97fa095c8af41754da83  $F" | sha256sum -c --quiet -

rm -rf "$OUT"; mkdir -p "$OUT/id1"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
git -C "$S" archive $COMMIT LICENSE README.md source | tar x -C "$T"
cp "$T/LICENSE" "$OUT/"; cp "$T"/source/*.h "$OUT/"
for f in "$T"/source/*.c; do            # ほかの機械につなぐ部分は使わない（代わりは q_main.c）
    case ${f##*/} in quakegeneric*|sys_null.c|vid_null.c|snd_null.c) ;; *) cp "$f" "$OUT/";; esac
done
cp tools/port/quake/*.[ch] tools/port/gameterm/*.[ch] lib/raylib/termscreen.c lib/raylib/termsixel.c lib/raylib/termkeys.c lib/raylib/termscreen.h lib/raylib/termscreen_int.h "$OUT/"
# 設定・セーブは、ゲームのデータと別のフォルダに
sed -i 's|^\(\s*\)COM_AddGameDirectory (va("%s/"GAMENAME, basedir) );|&\n\1extern char *q_home (void);\n\1COM_AddGameDirectory (q_home ());|' "$OUT/common.c"
grep -q 'q_home ()' "$OUT/common.c"
# 古い書き方で、C の決まりから外れているもの: 配列の終わりを越えて続けて書く、番地の入る表の 4 バイト境界、あふれるシフト
python3 - "$OUT" <<'P'
import sys
def sub(name, a, b):
    p = sys.argv[1] + "/" + name; s = open(p, encoding="latin-1", newline="").read()
    assert s.count(a) == 1, (name, a)
    open(p, "w", encoding="latin-1", newline="").write(s.replace(a, b))
sub("r_part.c", "avelocities[0][i] =", "avelocities[i / 3][i % 3] =")
sub("model.c", "out->vecs[0][j] = LittleFloat (in->vecs[0][j]);", "out->vecs[j / 4][j % 4] = LittleFloat (in->vecs[j / 4][j % 4]);")
sub("d_surf.c", "size = (int)&((surfcache_t *)0)->data[size];", "size = (int)offsetof(surfcache_t, data) + size;")
sub("d_surf.c", "size = (size + 3) & ~3;", "size = (size + 7) & ~7;")
sub("d_surf.c", '#include "quakedef.h"', '#include <stddef.h>\n#include "quakedef.h"')
p = sys.argv[1] + "/r_surf.c"; s = open(p, encoding="latin-1", newline="").read()     # 明るさの差（負にもなる）を、符号なしで引いていた
assert s.count("step = (r_lightptr[") == 8
open(p, "w", encoding="latin-1", newline="").write(s.replace("step = (r_lightptr[", "step = ((int)r_lightptr["))
p = sys.argv[1] + "/pr_edict.c"; s = open(p, encoding="latin-1", newline="").read()    # セーブのとき、LibreQuake の長い文があふれる
assert s.count("char\tline[256]") == 2
open(p, "w", encoding="latin-1", newline="").write(s.replace("char\tline[256]", "char\tline[4096]"))
# 撃つ向きは、マウスの矢印の場所（q_main.c の q_aim）。向きを送るのは、1.4 度刻みでなく 16 ビットで
sub("cl_input.c", "MSG_WriteAngle (&buf, cl.viewangles[i]);", "MSG_WriteShort (&buf, (int)(aim[i] * 65536 / 360) & 65535);")
sub("cl_input.c", "\tcl.cmd = *cmd;", "\textern void q_aim (float *angles, usercmd_t *cmd);\n\tvec3_t aim;\n\tq_aim (aim, cmd);\n\tcl.cmd = *cmd;")
sub("sv_user.c", "angle[i] = MSG_ReadAngle ();", "angle[i] = MSG_ReadShort () * (360.0 / 65536);")
sub("r_edge.c", "2000 << 24", "(int)(2000u << 24)")
P
unzip -qjo "$F" 'lite/id1/pak0.pak' 'lite/id1/pak1.pak' -d "$OUT/id1"
unzip -qo "$F" 'lite/id1/docs/*' -x 'lite/id1/docs/branding/*' -d "$T"; mv "$T/lite/id1/docs" "$OUT/id1/docs"      # ライセンスと作者
echo "-std=gnu99 -O2 -fopenmp" | tr ' ' '\n' > "$OUT/compile_flags.txt"
[ -z "$LINUX" ] || gcc -std=gnu99 -O2 -fcommon -fopenmp -w -no-pie -o "$W/quake-linux" "$OUT"/*.c -lm
echo "$OUT: $(ls "$OUT"/*.c | wc -l) .c files, $(du -sh "$OUT" | cut -f1)"
