// 書いたファイルを閉じて、全部書けたかを確かめる（sed・sort・uniq・xxd・tee）。SD カードがいっぱいのとき、fclose の戻り値を
// 見ないと、書けていないのに成功したことになる（2026-12-26。sed -i が元のファイルを空のものに置き換えた）
#pragma once
#include <errno.h>
#include <stdio.h>
#include <string.h>

// 書けていれば true。だめなら「PROG: NAME: 理由」を出す
static inline bool close_out(FILE *f, const char *prog, const char *name)
{
    bool bad = ferror(f);
    errno = 0;
    if (fclose(f) != 0)
        bad = true;
    if (bad)
        fprintf(stderr, "%s: %s: %s\n", prog, name, errno ? strerror(errno) : "write error");
    return !bad;
}
