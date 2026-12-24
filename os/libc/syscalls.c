// picolibc が OS に求める関数（doc/os.md）
// stdin・stdout・stderr は console.c、ファイルの操作は os/fs/vfs*.c、POSIX のほかの関数は posix*.c。

// POSIX の宣言（PATH_MAX など）も見えるようにする
#define _DEFAULT_SOURCE 1

#include <unistd.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/times.h>
#include <time.h>
#include "../kernel/smp.h"
#include "../kernel/memory.h"
#include "../kernel/clock.h"
#include "timer.h"
#include "uart.h"
#include "../kernel/app.h"
#include "../fs/vfs.h"
#include "../kernel/watchdog.h"

// exit/abort の行き先。アプリの実行中ならシェルへ戻る
void _exit(int status)
{
    app_exit(status);
    uart_puts("\n*** _exit(");
    uart_putdec((unsigned)status);
    uart_puts(")");
    kernel_halt("");    // 数秒後に再起動する（os/kernel/watchdog.c）
}

// 環境変数（getenv が参照する）。HOME は /root（Linux の root ユーザーと同じ。アプリが ~/.local などに設定を置く）。
// TZ はタイムゾーン（os/kernel/clock.c。date -z や nos.py が設定する。localtime が使う）
// PATH はアプリを探す場所（bin/sh/sh.c。/root/apps は自分のアプリ、/usr/bin は Monocs に付いてくるもの）。
// LANG は、アプリの setlocale(LC_ALL, "") が選ぶロケール（Monocs の文字はいつも UTF-8。os/libc/posix.c）。
// TERM は端末の型（2026-11-20、vim）。Monocs の端末はどれも xterm と同じに扱う（os/libc/termcap.c）。
// Linux では ssh・端末ソフトが渡すもの
// アプリ・シェルが変えると、自分用の写しを指す（os/libc/env.c）。
// 文字列は書き換えられる配列に置く（Linux と同じ。awk は「=」を一時的に 0 にして名前と値に分ける。2026-11-27。
// 文字列リテラルのままでは読み出し専用の .rodata にあり、書くと例外になった）
static char env_home[] = "HOME=/root", env_path[] = "PATH=/root/apps:/usr/bin", env_lang[] = "LANG=C.UTF-8",
            env_term[] = "TERM=xterm-256color";
static char *default_environ[] = { env_home, env_path, env_lang, env_term, clock_tz_string, nullptr };
char **environ = default_environ;

// 日時は os/kernel/clock.c（設定されるまでは、起動を 2026-01-01 00:00:00 UTC として数える）
int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
    (void)tz;
    int64_t us = clock_realtime_us();
    tv->tv_sec = us / 1000000;
    tv->tv_usec = us % 1000000;
    return 0;
}

// clock() から呼ばれる。picolibc の CLOCKS_PER_SEC は 1000000 なので、マイクロ秒で返す
static_assert(CLOCKS_PER_SEC == 1000000);

clock_t times(struct tms *buf)
{
    clock_t t = (clock_t)timer_now_us();
    buf->tms_utime = t;
    buf->tms_stime = 0;
    buf->tms_cutime = 0;
    buf->tms_cstime = 0;
    return t;
}

// _SC_NPROCESSORS_CONF・_SC_NPROCESSORS_ONLN・_SC_PHYS_PAGES・_SC_AVPHYS_PAGES は picolibc にないので、アプリには
// os/slimcc/run.c が定義を渡す（値は picolibc の _SC_* と重ならない 1000 番台）
#define MONOCS_SC_NPROCESSORS_CONF 1000
#define MONOCS_SC_NPROCESSORS_ONLN 1001
#define MONOCS_SC_PHYS_PAGES       1002
#define MONOCS_SC_AVPHYS_PAGES     1003

long sysconf(int name)
{
    switch (name) {
    case _SC_PAGESIZE:  return 4096;
    case _SC_CLK_TCK:   return 1000000;     // times() はマイクロ秒
    case _SC_OPEN_MAX:  return VFS_MAX_FILES;   // fd 0〜255（ファイル・ソケット・pipe で分け合う。os/fs/vfs.h）
    case MONOCS_SC_NPROCESSORS_CONF: return SMP_MAX_CORES;
    case MONOCS_SC_NPROCESSORS_ONLN: return smp_cores();  // アプリが使えるコア（コア 0 を含む。サービスのコアを除く）
    case MONOCS_SC_PHYS_PAGES:  return (long)((memory_heap_end() - memory_heap_start()) / 4096);
    case MONOCS_SC_AVPHYS_PAGES: return (long)((memory_heap_end() - memory_heap_start()) / 4096);
    default:            errno = EINVAL; return -1;
    }
}
