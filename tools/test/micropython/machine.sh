#!/bin/sh
# MicroPython の machine モジュールを試す。先に sh tools/port/micropython.sh と make sdimage
#   sh tools/test/micropython/machine.sh [KERNEL|hw]
#     既定は標準の slimcc 版を QEMU で（I2C に at24c と tmp105、SPI に w25q32 をつなぐ）。hw は NOS_HOST の実機
#     （何もつながない。/root/apps/micropython を先に送っておく）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd); K=${1:-$R/build/kslim/kernel8.img}; F=$R/tools/test/micropython/machine.py
if [ "$K" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    $N push "$F" /tmp/mpmachine.py > /dev/null
    $N --timeout 300 cmd 'micropython /tmp/mpmachine.py hw'
    exit
fi
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cp "$R/build/sdcard.img" "$T/sd.img"; P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test ::/root/apps 2>/dev/null || true
mcopy -s -i "$P" "$R/build/port/micropython-monocs" ::/root/apps/micropython
mcopy -i "$P" "$F" ::/root/test/m.py
export QEMU_EXTRA="-device at24c-eeprom,bus=i2c-bus.1,address=0x50,rom-size=256 -device tmp105,bus=i2c-bus.1,address=0x48 -device w25q32,bus=spi"
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 160 'until:/> :120' \
    'keys:micropython /root/test/m.py qemu > /root/test/o.txt 2>&1; echo al""l-end\r' 'until:all-end:400' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/o.txt "$T/o.txt" || { cat "$T/log"; exit 1; }
cat "$T/o.txt"; grep -q "^machine: all ok" "$T/o.txt"
