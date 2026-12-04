// <error.h>（glibc と同じ形。2026-12-04。中身は os/libc/linuxextra.c）
#ifndef _MONOCS_ERROR_H
#define _MONOCS_ERROR_H

#ifdef __cplusplus
extern "C" {
#endif

void error(int status, int errnum, const char *format, ...) __attribute__((format(printf, 3, 4)));
void error_at_line(int status, int errnum, const char *file, unsigned int line, const char *format, ...)
    __attribute__((format(printf, 5, 6)));
extern void (*error_print_progname)(void);
extern unsigned int error_message_count;
extern int error_one_per_line;

#ifdef __cplusplus
}
#endif

#endif
