#!/bin/sh
# Pi 5 の ModemManager に、Monocs の USB シリアル（/dev/ttyACM0）を調べさせない。
#   sh tools/pi5/setup-mmignore.sh          入れる
#   sh tools/pi5/setup-mmignore.sh remove   外す
#
# ModemManager は USB シリアルがつながるとモデムかどうか調べるためにポートを開く。開いた直後の
# Linux の端末はエコーが入っているので、Monocs のシェルの出力がそのまま入力として返り、
# 化けた行がシェルに打ち込まれうる。
# 2026-12-07 に化けた行が打ち込まれた件の原因は UART の線だった（これを入れても続き、UART を外したら
# 止まった）。これは念のために残す。
# Monocs の USB の機器は 1d6b:0104（os/board/rpi3/usb.c。Linux の g_multi と同じ ID）。
set -eu
RULE=/etc/udev/rules.d/90-monocs-mm-ignore.rules

if [ "${1:-}" = remove ]; then
    sudo rm -f "$RULE"
    sudo udevadm control --reload
    echo "removed $RULE"
    exit 0
fi

sudo tee "$RULE" > /dev/null <<'R'
# Monocs の USB シリアルを ModemManager に調べさせない（Monocs のリポジトリの tools/pi5/setup-mmignore.sh）
ATTRS{idVendor}=="1d6b", ATTRS{idProduct}=="0104", ENV{ID_MM_DEVICE_IGNORE}="1"
R
sudo udevadm control --reload
sudo udevadm trigger --subsystem-match=tty --action=change
echo "installed $RULE"
udevadm info -q property -n /dev/ttyACM0 2>/dev/null | grep ID_MM_DEVICE_IGNORE || true
