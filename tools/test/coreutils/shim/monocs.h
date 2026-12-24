// bin/ls.c を Linux でコンパイルして GNU と比べるための代わり（run.sh だけが使う）
#pragma once
#include <dirent.h>
static inline int monocs_term_cols(void) { return 80; }
static inline bool monocs_dirent_hidden(DIR *d) { (void)d; return false; }
