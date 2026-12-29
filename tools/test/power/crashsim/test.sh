#!/bin/sh
# 電源断の模擬（Linux）。FatFs と os/fs/diskio.c をそのままコンパイルし、pwrtest と同じ書き方をして、すべての
# コマンドの切れ目で電源が切れたイメージを fsck.fat と中身で調べる
#   sh tools/test/power/crashsim/test.sh [ITER] [CLUSTER_SECTORS]
# 環境変数 FILL=N: 空きを N クラスタだけにして、空いた場所を何度も使い直す（1 セクタのクラスタなら 1500 ぐらい）
# WORKER=N: 書き出しをサービスのコアが進める形（操作の途中に N 回に 1 回ぐらい割り込む。SEED=N で変える）。なければ前の形
set -eu
R=$(cd "$(dirname "$0")/../../../.." && pwd)
ITER=${1:-120}
SPC=${2:-1}
W=$(mktemp -d -p "${TMPDIR:-/dev/shm}")      # 切れ目ごとに 64MB を書くので、メモリの上に
trap 'rm -rf "$W"' EXIT
[ -f "$R/build/fatfs/ff.c" ] || make -C "$R" kernel-gcc > /dev/null
. "$R/tools/test/power/crashsim/stubs.sh"
# 1 セクタのキャッシュを小さくして、「カードにある中身」（remember_pre）がキャッシュに隠れないように
[ "${WORKER:-0}" = 0 ] || sed -i 's/^#define SC_ENTRIES .*/#define SC_ENTRIES 16/' "$W/fs/diskio.c"
CC="gcc -std=gnu2x -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w"
$CC -I"$W/inc" -I"$R/build/fatfs" -I"$R/os/fs" -o "$W/sim" "$R/tools/test/power/crashsim/sim.c" "$W/fs/diskio.c" "$W/fs/writeback.c" "$W/fs/blockcache.c" \
    "$R/build/fatfs/ff.c" "$R/build/fatfs/ffunicode.c"
gcc -O2 -o "$W/fsck" "$R/bin/fsck.fat.c"
SIZE=$(( SPC == 1 ? 65536 : 300000 ))
mkfs.vfat -F 32 -s "$SPC" -C "$W/base.img" $SIZE > /dev/null
"$W/sim" run "$W/base.img" "$W" "$ITER"
python3 "$R/tools/test/power/crashsim/crash.py" "$W" "$W/sim" "$W/fsck" ${STEP:-1}
