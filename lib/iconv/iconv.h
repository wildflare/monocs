// 文字コードの変換（-liconv）。Linux では C ライブラリにあるので、-l なしで使う
#ifndef _ICONV_H
#define _ICONV_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef void *iconv_t;

iconv_t iconv_open(const char *to, const char *from);
size_t iconv(iconv_t cd, char **restrict in, size_t *restrict in_left, char **restrict out, size_t *restrict out_left);
int iconv_close(iconv_t cd);
#ifdef __cplusplus
}
#endif
#endif
