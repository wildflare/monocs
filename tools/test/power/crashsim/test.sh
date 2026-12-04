#!/bin/sh
# 電源断の模擬（Linux）。FatFs と os/fs/diskio.c をそのままコンパイルし、pwrtest と同じ書き方をして、すべての
# コマンドの切れ目で電源が切れたイメージを fsck.fat と中身で調べる
#   sh tools/test/power/crashsim/test.sh [ITER] [CLUSTER_SECTORS]
set -eu
R=$(cd "$(dirname "$0")/../../../.." && pwd)
ITER=${1:-120}
SPC=${2:-1}
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
[ -f "$R/build/fatfs/ff.c" ] || make -C "$R" kernel-gcc > /dev/null
mkdir -p "$W/inc"
# diskio.c の SD カード・時計を、sim.c の代わりにつなぐ
sed -e 's|"../drivers/sd.h"|"sim_sd.h"|' -e 's|"../drivers/timer.h"|"sim_timer.h"|' "$R/os/fs/diskio.c" > "$W/diskio.c"
printf '#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#define SD_SECTOR_SIZE 512\nbool sd_init(void);\nbool sd_read(uint32_t, uint32_t, void *);\nbool sd_write(uint32_t, uint32_t, const void *);\n' > "$W/inc/sim_sd.h"
printf '#pragma once\n#include <stdint.h>\nuint64_t timer_now_us(void);\n' > "$W/inc/sim_timer.h"
CC="gcc -std=gnu2x -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w"
$CC -I"$W/inc" -I"$R/build/fatfs" -I"$R/os/fs" -o "$W/sim" "$R/tools/test/power/crashsim/sim.c" "$W/diskio.c" \
    "$R/build/fatfs/ff.c" "$R/build/fatfs/ffunicode.c"
gcc -O2 -o "$W/fsck" "$R/bin/fsck.fat.c"
SIZE=$(( SPC == 1 ? 65536 : 300000 ))
mkfs.vfat -F 32 -s "$SPC" -C "$W/base.img" $SIZE > /dev/null
"$W/sim" run "$W/base.img" "$W" "$ITER"
python3 "$R/tools/test/power/crashsim/crash.py" "$W" "$W/sim" "$W/fsck" ${STEP:-1}
