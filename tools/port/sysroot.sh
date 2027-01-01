#!/bin/sh
# Monocs のアプリが読むヘッダー（SD カードの /usr/include と /usr/lib/slimcc/include）を build/monocs-root に集める
# （2026-12-04）。tools/mkimg.sh がこれをそのまま SD カードに入れる。Linux のプログラムを Monocs に移すとき、
# Pi 5 で configure を流す・足りない関数を調べるのにも使う（tools/port/monocs-cc）。picolibc を作った後に。
#   /usr/lib/slimcc/include  slimcc-a64 付属（stdarg.h、stddef.h など。GCC の /usr/lib/gcc/…/include にあたる）
#   /usr/include             picolibc と Monocs（monocs.h、glob.h（picolibc の BSD 版を Linux と同じ形のものに
#                            置き換える）。curses は /usr/lib/ncursesw（-lncursesw。2026-12-15 から 1 本）、ソケット・poll など
#                            （picolibc にないもの、使えないもの（poll.h・arpa/inet.h）を Linux と同じ形のもので置き換える）
set -e
cd "$(dirname "$0")/../.."
R=build/monocs-root
I=os/api/include
rm -rf "$R"
mkdir -p "$R/usr/lib/slimcc" "$R/usr/include"
cp -r cc/slimcc_headers/include "$R/usr/lib/slimcc/"
cp -r build/picolibc-install/include/. "$R/usr/include/"
rm -f "$R/usr/include/iconv.h"          # iconv は /usr/lib/iconv（-liconv）。ヘッダーがないと、付け忘れを案内できる
cd "$I"
for f in monocs.h monocs_auth.h monocs_sysstat.h monocs_netinfo.h monocs_capture.h monocs_shell.h glob.h \
         poll.h netdb.h pthread.h semaphore.h threads.h omp.h dlfcn.h termcap.h utime.h ftw.h fts.h syslog.h error.h err.h net/if.h \
         sys/random.h sys/epoll.h sys/timerfd.h sys/uio.h sys/utsname.h sys/socket.h sys/un.h sys/poll.h sys/ioctl.h \
         sys/sysinfo.h sys/resource.h sys/termios.h \
         netinet/in.h netinet/tcp.h netinet/ip_icmp.h netinet/icmp6.h arpa/inet.h; do
    mkdir -p "../../../$R/usr/include/$(dirname "$f")"
    cp "$f" "../../../$R/usr/include/$f"
done
