// posix.c とその仲間（applocale.c・popen.c・posix_file.c・posix_proc.c・posix_time.c）の中だけの宣言
// ほかの部分は posix.h を読む

#pragma once

#include "../api/include/sys/uio.h"

// ---- posix.c ----
extern uint64_t app_cpu_base;
extern mode_t app_umask;

// ---- applocale.c ----
void posix_locale_names_reset(const char *name);

// ---- popen.c ----
void popen_app_end(void);
void tmpfile_app_end(void);

// ---- posix_proc.c ----
uint64_t posix_cpu_busy_us(void);
