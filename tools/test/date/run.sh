#!/bin/sh
# date +書式 が GNU の date と同じか（os/kernel/kcmd_date.c）。QEMU
#   sh tools/test/date/run.sh [KERNEL]   （既定は標準の slimcc 版。先に make sdimage）
set -e
R=$(cd "$(dirname "$0")/../../.." && pwd)
K=${1:-$R/build/kslim/kernel8.img}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
cat > "$T/formats" <<'F'
%s
%Y-%m-%d %H:%M:%S
%Y%m%d_%H%M%S
%F %T %R %D
%a %A %b %B %h
%c|%x|%X|%r
%C %d %e %g %G %H %I %j %k %l %m %M %S %u %U %V %w %W %y %Y
%-d %-m %-H %-I %-j %-M %-e %-k %-l
%_d %_m %_H %_j %0e %0k %0l
%5d|%_5d|%05e|%-5d|%10Y|%12s|%3S
%p %P %^a %^B %#p %#Z %#a %^Z
%10a|%-10a|%_10b|%010b|%^10A
%z %:z %::z %:::z %Z
%q %n%t%%|100%% done
%Ey %Od %EY
%Q %- abc %
plain text
F
gen() { # $1: 前に置く命令（時刻ごと）、残り: 時刻
    c=$1; shift
    for t in "$@"; do while IFS= read -r f; do printf "%s '+%s'\n" "$(printf "$c" "$t")" "$f"; done < "$T/formats"; done
}
TIMES="1 1234567890 1798012345 1767193200 1709164800 1735657199"
gen 'date -d @%s' $TIMES > "$T/linux.sh"
gen 'date -s @%s.1' $TIMES > "$T/monocs.sh"
TZ=JST-9 LC_ALL=C sh "$T/linux.sh" > "$T/want" 2>&1
printf 'date +%%N | wc -c\ndate +%%3N | wc -c\ndate -s "2026-12-23 08:09:10" +%%T\ndate -s 2026-12-23 08:09 +%%F_%%R\ndate +%%s extra 2>/dev/null || echo "rc $?"\n' >> "$T/monocs.sh"
printf '10\n4\n08:09:10\n2026-12-23_08:09\nrc 1\n' >> "$T/want"
cp "$R/build/sdcard.img" "$T/sd.img"
P="$T/sd.img@@1048576"
mmd -i "$P" ::/root/test 2>/dev/null || true
mcopy -i "$P" "$T/monocs.sh" ::/root/test/date.sh
python3 "$R/tools/test/qterm.py" "$K" "$T/sd.img" 40 150 'until:/> :120' \
    'keys:date -z +0900 > /dev/null; sh /root/test/date.sh > /root/test/got 2>&1; echo date""-end\r' 'until:date-end:60' > "$T/log" 2>&1 || true
mcopy -n -i "$P" ::/root/test/got "$T/got"
if diff "$T/want" "$T/got"; then echo "date: ok（$(wc -l < "$T/want") 行が GNU と同じ）"; else echo "NG: date"; exit 1; fi
