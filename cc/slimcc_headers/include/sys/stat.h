#ifndef _SLIMCC_SYS_STAT_H
#define _SLIMCC_SYS_STAT_H

#include_next <sys/stat.h>

// Monocs（picolibc）: utimensat・futimens の UTIME_NOW・UTIME_OMIT（Linux と同じ値。picolibc の sys/stat.h は関数を
// 宣言するが、この 2 つを定義しない。2026-11-27、fd。本体は os/libc/posix.c）
#if defined(__MONOCS__) && !defined(UTIME_NOW)
#define UTIME_NOW   ((1l << 30) - 1l)
#define UTIME_OMIT  ((1l << 30) - 2l)
#endif

#endif
