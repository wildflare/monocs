// mdv の Windows 版: gcc -include で、bin/mdv の全部のファイルの頭に読み込む。Windows にない関数を補う
#pragma once
#define __USE_MINGW_ANSI_STDIO 1
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

void win_start(int argc, char **argv);  // 標準入出力を素通しにし、引数の \ を / に

// Windows の wchar_t は 16 ビットなので、1 文字を 32 ビットで受けるものに替える
int win_wcwidth(uint32_t c);
uint32_t win_towlower(uint32_t c);
int win_iswalnum(uint32_t c), win_iswupper(uint32_t c);
#undef wcwidth
#define wcwidth win_wcwidth
#undef towlower
#define towlower win_towlower
#undef iswalnum
#define iswalnum win_iswalnum
#undef iswupper
#define iswupper win_iswupper

char *win_strndup(const char *s, size_t n);
char *win_strchrnul(const char *s, int c);
void *win_memmem(const void *s, size_t n, const void *t, size_t m);
char *win_strcasestr(const char *s, const char *t);
#define strndup win_strndup
#define strchrnul win_strchrnul
#define memmem win_memmem
#define strcasestr win_strcasestr
int win_clock(struct timespec *t);          // 起動してからの時間
#define clock_gettime(id, t) win_clock(t)
#define setenv(name, value, over) _putenv_s(name, value)
