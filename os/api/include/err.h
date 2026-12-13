// <err.h>（BSD・glibc と同じ形。2026-12-13。中身は os/libc/linuxextra.c）: 「プログラムの名前: 文: strerror(errno)」を
// 標準エラーに出す。err・errx はその後 exit
#ifndef _MONOCS_ERR_H
#define _MONOCS_ERR_H

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

void err(int eval, const char *fmt, ...) __attribute__((noreturn, format(printf, 2, 3)));
void errx(int eval, const char *fmt, ...) __attribute__((noreturn, format(printf, 2, 3)));
void warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void warnx(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void verr(int eval, const char *fmt, va_list ap) __attribute__((noreturn, format(printf, 2, 0)));
void verrx(int eval, const char *fmt, va_list ap) __attribute__((noreturn, format(printf, 2, 0)));
void vwarn(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));
void vwarnx(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

#ifdef __cplusplus
}
#endif

#endif
