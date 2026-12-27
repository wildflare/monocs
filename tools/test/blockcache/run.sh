#!/bin/sh
# 大きなファイルのキャッシュ（os/fs/blockcache.c）を、Linux で乱数の読み書きにかける（GCC の検査付き。約 20 秒）
#   sh tools/test/blockcache/run.sh [種の数]
set -eu
R=$(cd "$(dirname "$0")/../../.." && pwd); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; mkdir "$W/inc"
cp "$R"/os/fs/diskio.c "$R"/os/fs/writeback.c "$R"/os/fs/blockcache.c "$R"/os/fs/diskio_int.h "$R"/tools/test/blockcache/bctest.c "$W/"
printf '#pragma once\n#include <stdint.h>\n#include <stdbool.h>\n#define SD_SECTOR_SIZE 512\nbool sd_init(void);\nbool sd_read(uint32_t, uint32_t, void *);\nbool sd_write(uint32_t, uint32_t, const void *);\n' > "$W/inc/sd.h"
printf '#pragma once\n#include <stdint.h>\nuint64_t timer_now_us(void);\n' > "$W/inc/timer.h"
for max in 3 40 1024; do        # いっぱいになって使い回すとき、ならないとき
    gcc -std=gnu2x -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w -DBC_MAX=$max -I"$W/inc" -I"$R/build/fatfs" -I"$R/os/fs" \
        -o "$W/t$max" "$W"/*.c &
done
wait
for i in $(seq 1 "${1:-4}"); do for max in 3 40 1024; do echo "$W/t$max $i"; done; done | xargs -P4 -L1 sh -c '"$0" "$1" || exit 255'
