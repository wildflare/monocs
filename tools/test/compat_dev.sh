#!/bin/sh
# 実機で、Linux との互換の試験をまとめて流す（hwcheck.sh がカーネルごとに呼ぶ。単独でも動く）。
#   sh tools/test/compat_dev.sh [WEB_HOST]   （既定 example.com。Wi-Fi がつながっていなければ、その行は失敗と出る）
# 1. linuxapi.c（getopt・環境変数・文字列・正規表現・glob・ワイド文字・%ls・シグナル・popen）と linuxapi_nest.c
#    （system() の子の変更が親に残らない）: Linux（gcc・glibc、LANG=C.UTF-8）の出力と比べる
# 2. netapi.sh（ソケット・getaddrinfo・select・poll・alarm のうち、相手のいらないもの）
# 3. sockets/run.py（Pi 5 を相手に TCP・UDP・select のサーバー・DNS と HTTP）
# 4. SIGWINCH（telnet でつないで画面の大きさを変える。device/winch.c）
# 5. pthread（tools/test/pthread/pthtest.c）
# 6. OpenMP（tools/test/openmp/omptest.c）と target の GPU（tools/test/openmp/target.c gpu: GPU の結果が CPU と合う）
# 7. 同時に開ける fd（tools/test/fds/fdtest.c。ファイルとソケットで番号を分け合う）
# 8. 名前で選ぶ GPIO・I2C・PWM・SPI・softuart（device/named.c。何もつないでいないとき）
# 9. libevent（tools/test/event/run.sh: evtest.c が Linux と同じ、evhttp のサーバーに Pi 5 から curl）
# 10. epoll・timerfd（tools/test/epoll/eptest.c が Linux と同じ、net.sh: SO_REUSEPORT の待ち受けを epoll で）
# 11. dup・dup2（tools/test/dup/duptest.c が Linux と同じ）
# 12. ループバック（tools/test/loopback/lotest.c が Linux と同じ。127.0.0.1 の TCP・UDP）
# 13. アプリの _Thread_local 変数（tools/test/tls/run.sh）
# 14. _Complex（tools/test/complex/run.sh: 演算・* / の結果・呼び合い・<complex.h> が Linux と同じ）
# 15. 本物の curl（tools/test/curl/run.sh hw: https・TLS 1.2 と 1.3・証明書の誤りを断る・libcurl。インターネットへ出る）
# 16. ssh の exec（ssh HOST コマンド）の標準入力を poll・select で待つ（tools/test/sshexec/run.sh。Wi-Fi のときだけ）
# 17. iconv（tools/test/iconv/ictest.c が Linux と同じ）
# 18. 名前を付けた AF_UNIX（tools/test/unix/untest.c が Linux と同じ）
# 19. system() の戻り値（tools/test/sysret/sysret.c が Linux と同じ）
# 20. mDNS（NAME.local。tools/test/mdns/run.sh）
# 21. IPv6（tools/test/ipv6/run.sh）
# 22. BASIC（tools/test/basic: 決まった入力と、乱数のプログラムをインタプリタと C に直したもので比べる）
# Wi-Fi だけ（NOS_HOST）でも動く（結果は nos.py cmd で読む）。4 は USB の telnet が要るので、Wi-Fi のときは飛ばす
# 失敗があれば 1 で終わる
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
N="python3 $R/tools/uart/nos.py"
WEB=${1:-example.com}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0
ARGS='-a -b x --long=y --flag file1 -- -file2'

# 1. linuxapi
gcc -std=c2x -O1 -o "$T/linuxapi" "$R/tools/test/linuxapi.c"
gcc -std=c2x -O1 -o "$T/linuxapi_nest" "$R/tools/test/linuxapi_nest.c"
(cd "$T" && export LANG=C.UTF-8 && unset LC_ALL LC_CTYPE && ./linuxapi $ARGS > linux.txt &&
    ./linuxapi_nest -p 1 ./linuxapi | tail -2 > linux_nest.txt)
$N push "$R/tools/test/linuxapi.c" /tmp/linuxapi.c > /dev/null || { echo "push failed"; fail=1; }
$N push "$R/tools/test/linuxapi_nest.c" /tmp/linuxapi_nest.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 600 cmd "cd /tmp; cc -o linuxapi linuxapi.c && ./linuxapi $ARGS > la_out.txt; cc -o linuxapi_nest linuxapi_nest.c && ./linuxapi_nest -p 1 \"./linuxapi\" | tail -2 > la_nest.txt; cd /" > /dev/null 2>&1
$N cmd 'cat /tmp/la_out.txt' > "$T/out.txt"
$N cmd 'cat /tmp/la_nest.txt' > "$T/nest.txt"
if diff "$T/linux.txt" "$T/out.txt" > "$T/d"; then echo "linuxapi: ok ($(wc -l < "$T/out.txt") 行が Linux と同じ)"
else echo "linuxapi: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
if diff "$T/linux_nest.txt" "$T/nest.txt" > "$T/d"; then echo "linuxapi_nest: ok"
else echo "linuxapi_nest: DIFF"; cat "$T/d"; fail=1; fi

# 2. netapi
sh "$R/tools/test/netapi.sh" > "$T/netapi.txt" 2>&1 || fail=1
sed 's/^/netapi: /' "$T/netapi.txt" | head -20

# 3. sockets（期待する行がそろっているか）
python3 "$R/tools/test/sockets/run.py" "$WEB" > "$T/sock.txt" 2>&1
for want in 'tcp echo 1MB: match' 'tcp peek: match' 'tcp after shutdown: recv 0' 'nonblock connect: poll 1 out 1 so_error 0' \
    'closed port: refused' 'udp echo: match from port 1' 'udp timeout: -1 EAGAIN ~2s 1' \
    '3 clients echo 300KB each: match' 'server done: served 4, max concurrent 3'; do
    if ! grep -q "$want" "$T/sock.txt"; then echo "sockets: NG ($want)"; fail=1; fi
done
grep -q "^http $WEB: 200" "$T/sock.txt" && echo "sockets: http $WEB 200" || echo "sockets: http $WEB に届かない（Wi-Fi・DNS。失敗には数えない）"
grep -q 'tcp echo 1MB: match' "$T/sock.txt" && echo "sockets: tcp echo 1MB $(grep 'tcp echo' "$T/sock.txt" | grep -o '[0-9.]* s')"

# 4. SIGWINCH
if [ -n "${NOS_HOST:-}" ] && [ "$NOS_HOST" != 192.168.7.2 ]; then echo "sigwinch: skip（USB の telnet が要る）"; else
$N push "$R/tools/test/device/winch.c" /tmp/winch.c > /dev/null || { echo "push failed"; fail=1; }
python3 "$R/tools/test/tnterm.py" 24 80 'wait:1' 'keys:\r' 'until:> :5' 'keys:cc -o /tmp/winch /tmp/winch.c && /tmp/winch\r' 'until:winch ready:120' 'naws:30:90' \
    'until:winch got:10' 'wait:1' 'screen:winch' 'keys:exit\r' 'wait:1' > "$T/winch.txt" 2>&1
if grep -q 'winch got 1 size 30x90' "$T/winch.txt"; then echo "sigwinch: ok"
else echo "sigwinch: NG"; grep -a 'winch' "$T/winch.txt" | tail -3; fail=1; fi
fi
# 5. pthread（tools/test/pthread/pthtest.c。Linux と同じ出力、スレッドの exit・例外がアプリ全体を終わらせる、コアより多く作れる。
#    oversub.c: コアより多いスレッドが交代で動く（os/kernel/sched.c））
gcc -std=gnu2x -O1 -pthread -o "$T/pthtest" "$R/tools/test/pthread/pthtest.c"
"$T/pthtest" > "$T/pth_linux.txt"
$N push "$R/tools/test/pthread/pthtest.c" /tmp/pthtest.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; cc -o pthtest pthtest.c && ./pthtest > pth_out.txt; cc -o pthtest pthtest.c && ./pthtest exit; echo exit $? > pth_s.txt; cc -o pthtest pthtest.c && ./pthtest crash; echo crash $? >> pth_s.txt; cc -o pthtest pthtest.c && ./pthtest many >> pth_s.txt; cd /' > /dev/null 2>&1
$N cmd 'cat /tmp/pth_out.txt' > "$T/pth_out.txt"
$N cmd 'cat /tmp/pth_s.txt' > "$T/pth_s.txt"
printf 'exit 5\ncrash 139\nmade 8, then no error\nagain 0\n' > "$T/pth_want.txt"
if diff "$T/pth_linux.txt" "$T/pth_out.txt" > "$T/d" && diff "$T/pth_want.txt" "$T/pth_s.txt" >> "$T/d"; then
    echo "pthread: ok ($(wc -l < "$T/pth_out.txt") 行が Linux と同じ、exit・例外・コアより多く)"
else echo "pthread: DIFF"; cat "$T/d"; fail=1; fi
gcc -std=gnu2x -O1 -pthread -o "$T/oversub" "$R/tools/test/pthread/oversub.c"
"$T/oversub" > "$T/ov_linux.txt"
$N push "$R/tools/test/pthread/oversub.c" /tmp/oversub.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; cc -o oversub oversub.c && ./oversub > ov_out.txt; ./oversub exit; echo exit $? >> ov_out.txt; ./oversub crash; echo crash $? >> ov_out.txt; cd /' > /dev/null 2>&1
$N cmd 'cat /tmp/ov_out.txt' > "$T/ov_out.txt"
printf 'exit 7\ncrash 139\n' >> "$T/ov_linux.txt"
if diff "$T/ov_linux.txt" "$T/ov_out.txt" > "$T/d"; then echo "pthread oversub: ok ($(wc -l < "$T/ov_out.txt") 行。コアより多いスレッド)"
else echo "pthread oversub: DIFF"; cat "$T/d"; fail=1; fi
# 6. OpenMP（tools/test/openmp/omptest.c。GCC の -fopenmp と同じ出力）
gcc -O1 -fopenmp -o "$T/omptest" "$R/tools/test/openmp/omptest.c"
(unset OMP_NUM_THREADS; "$T/omptest" > "$T/omp_gcc.txt")
$N push "$R/tools/test/openmp/omptest.c" /tmp/omptest.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; cc -o omptest -fopenmp omptest.c && ./omptest > omp_out.txt; cd /' > /dev/null 2>&1
$N cmd 'cat /tmp/omp_out.txt' > "$T/omp_out.txt"
if diff "$T/omp_gcc.txt" "$T/omp_out.txt" > "$T/d"; then echo "openmp: ok ($(wc -l < "$T/omp_out.txt") 行が GCC の -fopenmp と同じ)"
else echo "openmp: DIFF (< GCC, > Monocs)"; cat "$T/d"; fail=1; fi
gcc -O1 -fopenmp -o "$T/target" "$R/tools/test/openmp/target.c" -lm
"$T/target" | grep -v cpu-only > "$T/target_gcc.txt"
$N push "$R/tools/test/openmp/target.c" /tmp/target.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; cc -o target -fopenmp target.c && ./target gpu > target_out.txt 2> target_err.txt; cd /' > /dev/null 2>&1
$N cmd 'cat /tmp/target_out.txt' > "$T/target_out.txt"
if diff "$T/target_gcc.txt" "$T/target_out.txt" > "$T/d"; then echo "openmp target (GPU): ok ($(wc -l < "$T/target_out.txt") 行)"
else echo "openmp target (GPU): DIFF (< GCC, > Monocs)"; cat "$T/d"; $N cmd 'cat /tmp/target_err.txt'; fail=1; fi
# 7. fd（Linux で ulimit -n を 256 にしたときと同じ出力）
gcc -O1 -o "$T/fdtest" "$R/tools/test/fds/fdtest.c"
"$T/fdtest" > "$T/fd_linux.txt"
$N push "$R/tools/test/fds/fdtest.c" /tmp/fdtest.c > /dev/null || { echo "push failed"; fail=1; }
# 出力はリダイレクトせずに受け取る（Monocs のリダイレクトは向け先のファイルに fd を 1 つ使い、番号がずれる）
$N --timeout 300 cmd 'cc -o /tmp/fdtest /tmp/fdtest.c && /tmp/fdtest' > "$T/fd_out.txt" 2>/dev/null
if diff "$T/fd_linux.txt" "$T/fd_out.txt" > "$T/d"; then echo "fds: ok ($(head -1 "$T/fd_out.txt"))"
else echo "fds: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 8. 名前で選ぶ GPIO・I2C・PWM
$N push "$R/tools/test/device/named.c" /tmp/named.c > /dev/null || { echo "push failed"; fail=1; }
if $N --timeout 300 cmd 'run -lgpio -li2c -lpwm -lspi -lsoftuart /tmp/named.c' > "$T/named.txt" 2>&1; then echo "named gpio/i2c/pwm/spi/softuart: ok"
else echo "named gpio/i2c/pwm/spi/softuart: NG"; grep -v "^ok" "$T/named.txt"; fail=1; fi
# 9. libevent
sh "$R/tools/test/event/run.sh" || fail=1
# 10. epoll
gcc -O1 -pthread -o "$T/eptest" "$R/tools/test/epoll/eptest.c" && "$T/eptest" > "$T/ep_linux.txt"
$N push "$R/tools/test/epoll/eptest.c" /tmp/eptest.c > /dev/null || fail=1
$N --timeout 300 cmd 'cd /tmp; cc -o eptest eptest.c && ./eptest > ep_out.txt' > /dev/null 2>&1
$N cmd 'cat /tmp/ep_out.txt' > "$T/ep_out.txt"
if diff "$T/ep_linux.txt" "$T/ep_out.txt" > "$T/d"; then echo "epoll: ok ($(wc -l < "$T/ep_out.txt") 行が Linux と同じ)"
else echo "epoll: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
sh "$R/tools/test/epoll/net.sh" || fail=1
# 11. dup（標準入力は /dev/null。出力はリダイレクトせずに受け取る。dup2 で fd 1 を付け替える試験があるため）
gcc -std=c2x -O1 -o "$T/duptest" "$R/tools/test/dup/duptest.c" && "$T/duptest" < /dev/null > "$T/dup_linux.txt"
$N push "$R/tools/test/dup/duptest.c" /tmp/duptest.c > /dev/null || fail=1
$N --timeout 300 cmd 'cd /tmp; cc -o duptest duptest.c && ./duptest < /dev/null > dup_out.txt' > /dev/null 2>&1
$N cmd 'cat /tmp/dup_out.txt' | tr -d '\r' > "$T/dup_out.txt"
if diff "$T/dup_linux.txt" "$T/dup_out.txt" > "$T/d"; then echo "dup: ok ($(wc -l < "$T/dup_out.txt") 行が Linux と同じ)"
else echo "dup: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 11b. socketpair と SCM_RIGHTS（2026-12-13）
gcc -std=c2x -O1 -o "$T/sptest" "$R/tools/test/sockpair/sptest.c" && "$T/sptest" < /dev/null > "$T/sp_linux.txt"
$N push "$R/tools/test/sockpair/sptest.c" /tmp/sptest.c > /dev/null || fail=1
$N --timeout 300 cmd 'cd /tmp; cc -o sptest sptest.c && ./sptest < /dev/null > sp_out.txt' > /dev/null 2>&1
$N cmd 'cat /tmp/sp_out.txt' | tr -d '\r' > "$T/sp_out.txt"
if diff "$T/sp_linux.txt" "$T/sp_out.txt" > "$T/d"; then echo "socketpair: ok ($(wc -l < "$T/sp_out.txt") 行が Linux と同じ)"
else echo "socketpair: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 12. ループバック
sh "$R/tools/test/loopback/run.sh" hw || fail=1
# 13. _Thread_local
sh "$R/tools/test/tls/run.sh" hw || fail=1
# 14. _Complex
sh "$R/tools/test/complex/run.sh" hw || fail=1
# 15. curl
sh "$R/tools/test/curl/run.sh" hw || fail=1
# 16. ssh の exec の標準入力の poll・select（NOS_HOST のときだけ）
if [ -n "$NOS_HOST" ]; then sh "$R/tools/test/sshexec/run.sh" || fail=1; fi
# 16b. つなぎ直したとき、打ちかけの行が動かない（2026-12-27）
if [ -n "$NOS_HOST" ]; then python3 "$R/tools/test/reconnect/run.py" || fail=1; fi
# 17. iconv
gcc -O1 -o "$T/ictest" "$R/tools/test/iconv/ictest.c"
"$T/ictest" > "$T/ic_linux.txt"
$N push "$R/tools/test/iconv/ictest.c" /tmp/ictest.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'run -liconv /tmp/ictest.c' | tr -d '\r' > "$T/ic_out.txt"
if diff "$T/ic_linux.txt" "$T/ic_out.txt" > "$T/d"; then echo "iconv: ok ($(wc -l < "$T/ic_out.txt") 行が Linux と同じ)"
else echo "iconv: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 18. 名前を付けた AF_UNIX（2026-12-18）
gcc -O1 -o "$T/untest" "$R/tools/test/unix/untest.c" -lpthread
(cd "$T" && ./untest < /dev/null > un_linux.txt)
$N push "$R/tools/test/unix/untest.c" /tmp/untest.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; run untest.c < /dev/null' | tr -d '\r' > "$T/un_out.txt"
if diff "$T/un_linux.txt" "$T/un_out.txt" > "$T/d"; then echo "unix: ok ($(wc -l < "$T/un_out.txt") 行が Linux と同じ)"
else echo "unix: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 19. system() の戻り値（WIFSIGNALED。Ctrl-C の場合は QEMU の tools/test/sysret/run.sh だけ）
gcc -O1 -o "$T/sysret" "$R/tools/test/sysret/sysret.c"
(cd "$T" && ./sysret > sr_linux.txt 2>/dev/null)
$N push "$R/tools/test/sysret/sysret.c" /tmp/sysret.c > /dev/null || { echo "push failed"; fail=1; }
$N --timeout 300 cmd 'cd /tmp; cc -o sysret sysret.c && ./sysret 2>/dev/null' | tr -d '\r' > "$T/sr_out.txt"
if diff "$T/sr_linux.txt" "$T/sr_out.txt" > "$T/d"; then echo "sysret: ok ($(wc -l < "$T/sr_out.txt") 行が Linux と同じ)"
else echo "sysret: DIFF (< Linux, > Monocs)"; cat "$T/d"; fail=1; fi
# 20. mDNS
sh "$R/tools/test/mdns/run.sh" || fail=1
# 21. IPv6（::1。Linux と比べる）
sh "$R/tools/test/ipv6/run.sh" hw || fail=1
# 22. BASIC
sh "$R/tools/test/basic/run.sh" hw || fail=1
sh "$R/tools/test/basic/monocs.sh" hw || fail=1
# 23. C の規格の残りの関数（math.h・fenv.h など）
sh "$R/tools/test/cstd/run.sh" hw || fail=1
# 24. C23・threads.h・pthread_cancel・shutdown
sh "$R/tools/test/c23/run.sh" hw || fail=1
[ $fail -eq 0 ] && echo "compat: すべて ok" || echo "compat: 失敗あり"
exit $fail
