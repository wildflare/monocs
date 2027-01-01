// OS API の関数表。一覧は api.def

// POSIX・BSD の関数（strdup など）の宣言も見えるようにする
#define _MONOCS_API_TABLE     // math.h に C23 の数学関数を宣言させない（API_EXT で宣言する。GCC 版は元の math.h を読むので）
#define _DEFAULT_SOURCE 1

#include <assert.h>
#include <complex.h>
#include <ctype.h>
#include <inttypes.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fenv.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utime.h>
#include <sys/time.h>
#include <time.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <wchar.h>
#include <libgen.h>
#include <langinfo.h>
#include <uchar.h>
#include <sys/times.h>
#include <sys/stat.h>
// GNU の拡張（string.h は _GNU_SOURCE のときだけ宣言する）と、posix.c の lstat
char *strcasestr(const char *haystack, const char *needle);
int lstat(const char *restrict path, struct stat *restrict st);
size_t __locale_mb_cur_max(void);
// GNU 版の strerror_r・qsort_r（カーネルの api.c は _GNU_SOURCE でないので、ヘッダーはこの名前を POSIX 版・BSD 版に
// 読み替える。アプリが qsort_r・strerror_r の名前で探すのは、_GNU_SOURCE でコンパイルしたもの）
// アプリの setlocale（os/libc/posix.c。posix.h は sys/types.h を読み、lwIP の BYTE_ORDER とぶつかるので、宣言だけ）
char *app_setlocale(int category, const char *name);
// GNU などの拡張（fenv.h が見せるかは、コンパイラによって違う）
extern char lib_feenableexcept[] __asm__("feenableexcept"), lib_fedisableexcept[] __asm__("fedisableexcept"), lib_fegetexcept[] __asm__("fegetexcept");
extern char lib_fesetexcept[] __asm__("fesetexcept"), lib_fegetmode[] __asm__("fegetmode"), lib_fesetmode[] __asm__("fesetmode");
int app_fegetenv(fenv_t *env);              // os/arch/aarch64/app_fenv.c
int app_fesetenv(const fenv_t *env);
int app_feholdexcept(fenv_t *env);
int app_feupdateenv(const fenv_t *env);
extern char **__argv;       // プログラムの argv（os/libc/posix.c）
int app_fflush(FILE *f);
FILE *app_fopen(const char *path, const char *mode);
FILE *app_fdopen(int fd, const char *mode);
int app_fileno(FILE *f);
int app_open(const char *path, int flags, ...);
char *app_nl_langinfo(nl_item item);      // CODESET は glibc と同じ（os/libc/posix.c）    // 標準入力・出力・エラーは 0・1・2（os/libc/posix.c）
void app_error(int status, int errnum, const char *format, ...);   // error（os/libc/linuxextra.c）
// err.h（os/libc/linuxextra.c）
void app_err(int eval, const char *fmt, ...);
void app_errx(int eval, const char *fmt, ...);
void app_warn(const char *fmt, ...);
void app_warnx(const char *fmt, ...);
void app_verr(int eval, const char *fmt, va_list ap);
void app_verrx(int eval, const char *fmt, va_list ap);
void app_vwarn(const char *fmt, va_list ap);
void app_vwarnx(const char *fmt, va_list ap);
void app_error_at_line(int status, int errnum, const char *file, unsigned int line, const char *format, ...);
// getopt の「-」だけの語を glibc と同じに（os/libc/posix.c。表には番地だけ要るので、形は問わない）
int app_getopt(void);
int app_getopt_long(void);
int app_getopt_long_only(void);
// tm_gmtoff・tm_zone も埋める localtime などの版（os/libc/posix.c。表には番地だけ要るので、形は問わない）
extern char app_localtime[], app_localtime_r[], app_gmtime[], app_gmtime_r[], app_mktime[], app_timegm[];
extern char gnu_strerror_r[] __asm__("strerror_r");
extern char gnu_qsort_r[] __asm__("qsort_r");
#include "exception.h"
#include "../kernel/app.h"
#include "../libc/env.h"
#include "../kernel/clock.h"
#include "../net/udp_api.h"
#include "../net/capture.h"
#include "../net/dns_api.h"
#include "../net/net.h"
#include "qpu.h"
#include "wifi_auto.h"
#include "api.h"
#include "include/ftw.h"
#include "include/fts.h"

// picolibc の wchar.h は XSI（_XOPEN_SOURCE）のときだけ宣言する。カーネルは -std=c23 なので自分で書く
int wcwidth(wchar_t c);
#include "led.h"
#include "timer.h"
#include "uart.h"
#include "../slimcc/cmd.h"
#include "../kernel/lock.h"
#include "../kernel/smp.h"
#include "../kernel/term.h"
#include "../kernel/contap.h"
#include "../kernel/rexec.h"
#include "include/monocs_sysstat.h"
void sysstat_get(MonocsSysStat *st);
#include "../kernel/klog.h"
#include "include/pthread.h"
#include "include/semaphore.h"
#include "include/threads.h"
#include "include/omp.h"
#include "../libc/omp_os.h"
#include "../net/tcp_api.h"
#include "../fs/vfs.h"
#include "../kernel/kshell.h"
#include "../kernel/kcmd.h"
#include "../slimcc/plan.h"

// ヘッダーにない関数は、アドレスだけ使うので型を問わない宣言にする（GCC は、中に持つ関数の名前だと知らせてくる）
#pragma GCC diagnostic ignored "-Wbuiltin-declaration-mismatch"
#define API(name)
#define API_EXT(name) extern char name[];
#define API_AS(name, impl)
// TLS の変数のアドレスはコアごとに違い、定数にならないので、求める関数を作る
#define API_TLS(name) static const void *tls_addr_##name(void) { return &(name); }
#include "api.def"
#undef API
#undef API_EXT
#undef API_AS
#undef API_TLS

// errno は picolibc の errno.h で _Thread_local の変数として宣言される
const struct os_api_entry os_api_table[] = {
#define API(name) { #name, (const void *)&(name), false },
#define API_EXT(name) { #name, (const void *)(name), false },
#define API_AS(name, impl) { #name, (const void *)&(impl), false },
#define API_TLS(name) { #name, (const void *)tls_addr_##name, true },
#include "api.def"
#undef API
#undef API_EXT
#undef API_AS
#undef API_TLS
};

const size_t os_api_count = sizeof(os_api_table) / sizeof(os_api_table[0]);
