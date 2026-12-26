// fclose。picolibc のものは、残りを書き出せなかったことを返さない（ロックを返す __flockfile_close の中の fflush の結果を
// 捨て、__bufio_close も結果を close の結果で上書きする）。SD カードがいっぱいのとき、書けていないのに 0 が返り、
// fclose を確かめているプログラムも気づけなかった（2026-12-26）。
// カーネルで定義して picolibc の同じ名前の関数より先にリンクする（malloc.c と同じ）。third_party は変えない
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/lock.h>

int fclose(FILE *f)
{
    int r = fflush(f), e = errno;
#ifdef __STDIO_LOCKING
    if (f->lock && f->lock != (_LOCK_RECURSIVE_T)(uintptr_t)1)      // 1 は __LOCK_NONE（libc/stdio/local-stdio.h）
        __retarget_lock_close(f->lock);
#endif
    struct __file_close *c = (struct __file_close *)f;
    if ((f->flags & __SCLOSE) && c->close && c->close(f) != 0)
        return EOF;
    if (r != 0)
        errno = e;
    return r;
}
