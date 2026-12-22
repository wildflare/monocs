// fts（BSD・glibc と同じ形と値。2026-12-22、FreeBSD の grep。本体は os/libc/fts.c）。フォルダの木をたどる。
// FAT にはシンボリックリンクがないので、FTS_LOGICAL・FTS_PHYSICAL・FTS_COMFOLLOW は同じ動き。カレントディレクトリは
// 変えない（いつも FTS_NOCHDIR。fts_accpath は fts_path と同じ）
#ifndef _FTS_H
#define _FTS_H 1

#include <sys/types.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _ftsent {
    struct _ftsent *fts_cycle;      // 使わない（NULL）
    struct _ftsent *fts_parent;     // 上のフォルダ
    struct _ftsent *fts_link;       // 同じフォルダの次のもの
    long fts_number;                // 使う人が自由に使う
    void *fts_pointer;              // 使う人が自由に使う
    char *fts_accpath;
    char *fts_path;                 // 始めのパスから（次の fts_read まで有効）
    int fts_errno;
    int fts_symfd;
    unsigned short fts_pathlen;
    unsigned short fts_namelen;
    ino_t fts_ino;
    dev_t fts_dev;
    nlink_t fts_nlink;
#define FTS_ROOTPARENTLEVEL -1
#define FTS_ROOTLEVEL       0
    short fts_level;
#define FTS_D       1       // フォルダ（中より先に）
#define FTS_DC      2       // 輪（来ない）
#define FTS_DEFAULT 3       // ほか
#define FTS_DNR     4       // 読めないフォルダ
#define FTS_DOT     5       // . と ..（FTS_SEEDOT のとき）
#define FTS_DP      6       // フォルダ（中より後に）
#define FTS_ERR     7
#define FTS_F       8       // ふつうのファイル
#define FTS_INIT    9
#define FTS_NS      10      // stat できない
#define FTS_NSOK    11      // stat していない（FTS_NOSTAT）
#define FTS_SL      12
#define FTS_SLNONE  13
#define FTS_W       14
    unsigned short fts_info;
    unsigned short fts_flags;
#define FTS_AGAIN   1       // もう一度返す
#define FTS_FOLLOW  2
#define FTS_NOINSTR 3
#define FTS_SKIP    4       // フォルダの中へ進まない
    unsigned short fts_instr;
    struct stat *fts_statp;
    char fts_name[1];
} FTSENT;

typedef struct {
    struct _ftsent *fts_cur;
    struct _ftsent *fts_child;
    struct _ftsent **fts_array;
    dev_t fts_dev;
    char *fts_path;
    int fts_rfd;
    int fts_pathlen;
    int fts_nitems;
    int (*fts_compar)(const void *, const void *);
#define FTS_COMFOLLOW   0x0001
#define FTS_LOGICAL     0x0002
#define FTS_NOCHDIR     0x0004
#define FTS_NOSTAT      0x0008
#define FTS_PHYSICAL    0x0010
#define FTS_SEEDOT      0x0020
#define FTS_XDEV        0x0040
#define FTS_WHITEOUT    0x0080
#define FTS_OPTIONMASK  0x00ff
#define FTS_NAMEONLY    0x0100
#define FTS_STOP        0x0200
    int fts_options;
} FTS;

FTS *fts_open(char *const *, int, int (*)(const FTSENT **, const FTSENT **));
FTSENT *fts_read(FTS *);
FTSENT *fts_children(FTS *, int);
int fts_set(FTS *, FTSENT *, int);
int fts_close(FTS *);

#ifdef __cplusplus
}
#endif

#endif
