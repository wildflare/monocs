// ftw・nftw（Linux の glibc と同じ形と値。picolibc には ftw.h がない。2026-11-27、ユーザーのファイルマネージャー fd。
// 本体は os/libc/ftw.c）。FAT にはシンボリックリンクがないので FTW_SL・FTW_SLN は来ない。FTW_MOUNT は何もしない
// （区画は 1 つ）。nopenfd は見ない（フォルダは読み切ってから下へ進むので、開いたままにしない）
#ifndef _FTW_H
#define _FTW_H 1

#include <sys/types.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

// コールバックの 3 つ目の引数（種類）
enum {
    FTW_F,          // ふつうのファイル
    FTW_D,          // フォルダ（中より先に）
    FTW_DNR,        // 読めないフォルダ
    FTW_NS,         // stat できない
    FTW_SL,         // シンボリックリンク
    FTW_DP,         // フォルダ（FTW_DEPTH のとき、中より後に）
    FTW_SLN,        // 先のないシンボリックリンク
};

// nftw の flags
enum {
    FTW_PHYS = 1,
    FTW_MOUNT = 2,
    FTW_CHDIR = 4,
    FTW_DEPTH = 8,
#ifdef _GNU_SOURCE
    FTW_ACTIONRETVAL = 16,
#endif
};

#ifdef _GNU_SOURCE
// FTW_ACTIONRETVAL のときのコールバックの戻り値
enum {
    FTW_CONTINUE = 0,
    FTW_STOP = 1,
    FTW_SKIP_SUBTREE = 2,
    FTW_SKIP_SIBLINGS = 3,
};
#endif

struct FTW {
    int base;       // path の中の、最後の名前の位置
    int level;      // 始めのパスからの深さ（始めは 0）
};

typedef int (*__ftw_func_t)(const char *path, const struct stat *st, int type);
typedef int (*__nftw_func_t)(const char *path, const struct stat *st, int type, struct FTW *ftw);

int ftw(const char *dir, __ftw_func_t fn, int nopenfd);
int nftw(const char *dir, __nftw_func_t fn, int nopenfd, int flags);

#ifdef __cplusplus
}
#endif

#endif
