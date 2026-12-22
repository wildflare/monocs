// FreeBSD の grep（third_party/grep）を Monocs・Linux でコンパイルするための定義（-include で先に読む）
#pragma once
#include <stdint.h>
#include <err.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define __DECONST(type, v) ((type)(uintptr_t)(v))
#define MAP_NOCORE 0
#define MAP_NOSYNC 0
#define warnc(e, ...) (errno = (e), warn(__VA_ARGS__))

// egrep・fgrep・rgrep の名前では動かさない
#define getprogname() "grep"

// 画面に出すときは、合ったところに色を付ける（Linux の alias grep='grep --color=auto' と同じ）。GREP_OPTIONS が
// あればそちら。grep は受け取った文字列を書き換えるので、書ける配列で渡す
static inline char *grep_getenv(const char *name)
{
    static char defaults[] = "--color=auto";
    char *v = getenv(name);
    return !v && !strcmp(name, "GREP_OPTIONS") && isatty(STDOUT_FILENO) ? defaults : v;
}
#define getenv(name) grep_getenv(name)
