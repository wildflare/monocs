#!/bin/sh
# run.sh から: Monocs で描いた絵が Linux と同じか（monocs: QEMU、hw: 実機。実機では、ssh の先の端末に出た絵も比べる）
T=$(cd "$(dirname "$0")" && pwd) R=$(cd "$(dirname "$0")/../../.." && pwd) D=$2
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
(cd "$D" && RAYLIB_TERMINAL=none ./same mine.txt < /dev/null > /dev/null)
if [ "$1" = hw ]; then
    N="python3 $R/tools/uart/nos.py"
    for f in same.c random.c scribble.h; do $N push "$T/$f" /tmp/raytest/$f > /dev/null || exit 1; done
    $N cmd ' cd /tmp/raytest; export RAYLIB_TERMINAL=none; time run -lraylib same.c list.txt' || exit 1
    curl -s -o "$W/scenes.raw" "http://${NOS_HOST:-192.168.7.2}/tmp/raytest/scenes.raw"
    python3 "$T/same.py" "$D/scenes.raw" "$W/scenes.raw" "$D/mine.txt" || exit 1
    exec python3 "$T/test.py" "$D" hw
fi
K=${KERNEL:-$R/build/kslim/kernel8.img}
cp "$R/build/sdcard.img" "$W/sd.img"
mmd -i "$W/sd.img@@1048576" ::/root/test
printf 'cd /root/test\nexport RAYLIB_TERMINAL=none\nrun -lraylib same.c list.txt\necho end $?\nsync\n' > "$W/t.sh"
mcopy -i "$W/sd.img@@1048576" "$T/same.c" "$T/scribble.h" "$W/t.sh" ::/root/test/
python3 "$R/tools/test/qdrive.py" "$K" "$W/sd.img" 300 -- 'sh /root/test/t.sh' > "$W/log" 2>&1
mcopy -i "$W/sd.img@@1048576" ::/root/test/scenes.raw "$W/" 2> /dev/null || { echo "FAIL  no pictures"; tail -20 "$W/log"; exit 1; }
python3 "$T/same.py" "$D/scenes.raw" "$W/scenes.raw" "$D/mine.txt"
