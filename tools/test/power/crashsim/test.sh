#!/bin/sh
# 電源断の模擬（Linux）。FatFs と os/fs/diskio.c をそのままコンパイルし、pwrtest と同じ書き方をして、すべての
# コマンドの切れ目で電源が切れたイメージを fsck.fat と中身で調べる
#   sh tools/test/power/crashsim/test.sh [ITER] [CLUSTER_SECTORS]
# 環境変数 FILL=N: 空きを N クラスタだけにして、空いた場所を何度も使い直す（1 セクタのクラスタなら 1500 ぐらい）
set -eu
R=$(cd "$(dirname "$0")/../../../.." && pwd)
ITER=${1:-120}
SPC=${2:-1}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
[ -f "$R/build/fatfs/ff.c" ] || make -C "$R" kernel-gcc > /dev/null
mkdir -p "$W/inc"
# diskio.c・writeback.c の SD カード・時計（sd.h・timer.h）を、sim.c の代わりにつなぐ
cp "$R/os/fs/diskio.c" "$R/os/fs/writeback.c" "$R/os/fs/blockcache.c" "$R/os/fs/diskio_int.h" "$W/"
printf '#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#define SD_SECTOR_SIZE 512\nbool sd_init(void);\nbool sd_read(uint32_t, uint32_t, void *);\nbool sd_write(uint32_t, uint32_t, const void *);\n' > "$W/inc/sd.h"
printf '#pragma once\n#include <stdint.h>\nuint64_t timer_now_us(void);\n' > "$W/inc/timer.h"
CC="gcc -std=gnu2x -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w"
$CC -I"$W/inc" -I"$R/build/fatfs" -I"$R/os/fs" -o "$W/sim" "$R/tools/test/power/crashsim/sim.c" "$W/diskio.c" "$W/writeback.c" "$W/blockcache.c" \
    "$R/build/fatfs/ff.c" "$R/build/fatfs/ffunicode.c"
gcc -O2 -o "$W/fsck" "$R/bin/fsck.fat.c"
SIZE=$(( SPC == 1 ? 65536 : 300000 ))
mkfs.vfat -F 32 -s "$SPC" -C "$W/base.img" $SIZE > /dev/null
"$W/sim" run "$W/base.img" "$W" "$ITER"
python3 "$R/tools/test/power/crashsim/crash.py" "$W" "$W/sim" "$W/fsck" ${STEP:-1}
