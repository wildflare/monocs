// ファイルの関数の補い: lstat・readlink・link、日時（utimes・futimens など）、readv・writev、access・realpath

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utime.h>
#include <unistd.h>
#include "posix.h"
#include "../fs/vfs.h"
#include <malloc.h>
#include "../api/include/sys/resource.h"
#include "posix_int.h"

// ---- ファイル ----

// FAT にはシンボリックリンクがないので、lstat は stat と同じ
int lstat(const char *restrict path, struct stat *restrict st)
{
    return stat(path, st);
}

// readlink: FAT にはシンボリックリンクがない（あるものはリンクでないので EINVAL。Linux と同じ）。symlink・link は
// 作れない（Linux の vfat と同じ EPERM）
ssize_t readlink(const char *restrict path, char *restrict buf, size_t size)
{
    (void)buf;
    (void)size;
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    errno = EINVAL;
    return -1;
}

int symlink(const char *target, const char *path)
{
    (void)target;
    (void)path;
    errno = EPERM;
    return -1;
}

int link(const char *from, const char *to)
{
    (void)from;
    (void)to;
    errno = EPERM;
    return -1;
}

// utimes（マイクロ秒の形）: FAT は書き換えた日時を 2 秒の単位で持つだけ（utime と同じ。os/fs/vfs.c）
int utimes(const char *path, const struct timeval tv[2])
{
    if (!tv)
        return utime(path, nullptr);
    struct utimbuf t = {.actime = tv[0].tv_sec, .modtime = tv[1].tv_sec};
    return utime(path, &t);
}

// futimens・utimensat（ナノ秒の形。2026-11-27、fd のコピーが日時を写す）: FAT が持つのは書き換えた日時（2 秒の単位）
// だけなので、times[1] だけを使う（times[0] の読んだ日時は持てない）。UTIME_NOW・UTIME_OMIT は Linux と同じ値
// （picolibc の sys/stat.h にはない）
#ifndef UTIME_NOW
#define UTIME_NOW   ((1l << 30) - 1l)
#define UTIME_OMIT  ((1l << 30) - 2l)
#endif

static int utime_ts(const char *path, const struct timespec times[2])
{
    if (!times || times[1].tv_nsec == UTIME_NOW)
        return utime(path, nullptr);
    for (int i = 0; i < 2; i++) {
        long ns = times[i].tv_nsec;
        if (ns != UTIME_NOW && ns != UTIME_OMIT && (ns < 0 || ns >= 1000000000l)) {
            errno = EINVAL;
            return -1;
        }
    }
    if (times[1].tv_nsec == UTIME_OMIT) {
        struct stat st;
        return stat(path, &st);
    }
    struct utimbuf t = {.actime = times[1].tv_sec, .modtime = times[1].tv_sec};
    return utime(path, &t);
}

int futimens(int fd, const struct timespec times[2])
{
    char path[512];
    int r = vfs_fd_path_for_utime(fd, path, sizeof(path));
    if (r != 0)
        return r < 0 ? -1 : 0;
    return utime_ts(path, times);
}

// AT_SYMLINK_NOFOLLOW は何も変えない（シンボリックリンクがない）
int utimensat(int dfd, const char *path, const struct timespec times[2], int flags)
{
    (void)flags;
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof(buf));
    return p ? utime_ts(p, times) : -1;
}

// lchown: chown と同じ（持ち主の印がない。os/fs/vfs.c）
int lchown(const char *path, uid_t owner, gid_t group)
{
    return chown(path, owner, group);
}

// mkfifo: FAT には名前付きパイプを作れない（Linux の vfat と同じ EPERM。同じプログラムの中の pipe は os/libc/pipe.c）
int mkfifo(const char *path, mode_t mode)
{
    (void)path;
    (void)mode;
    errno = EPERM;
    return -1;
}

// iov の順に read か write する（足りなければそこまで）
static ssize_t rw_vec(int fd, const struct iovec *iov, int iovcnt, bool writing)
{
    if (iovcnt < 0 || iovcnt > UIO_MAXIOV) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        ssize_t n = writing ? write(fd, iov[i].iov_base, iov[i].iov_len) : read(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0)
            return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].iov_len)
            break;
    }
    return total;
}

ssize_t readv(int fd, const struct iovec *iov, int iovcnt)
{
    return rw_vec(fd, iov, iovcnt, false);
}

ssize_t writev(int fd, const struct iovec *iov, int iovcnt)
{
    return rw_vec(fd, iov, iovcnt, true);
}

int access(const char *path, int mode)
{
    (void)mode;     // 読み書きの権限はない（FAT）。あれば何でもできる
    struct stat st;
    return stat(path, &st);
}

// 絶対パスにし、「.」「..」と重なった「/」を取り除く。ファイルがなければ NULL（POSIX と同じ）。
// シンボリックリンクはない（FAT）
char *realpath(const char *restrict path, char *restrict resolved)
{
    if (!path || !*path) {
        errno = ENOENT;
        return nullptr;
    }
    char buf[PATH_MAX];
    size_t len = 0;
    if (path[0] != '/') {
        if (!getcwd(buf, sizeof(buf)))
            return nullptr;
        len = strlen(buf);
        if (len == 1)
            len = 0;    // "/"
    }
    for (const char *p = path; *p;) {
        while (*p == '/')
            p++;
        const char *q = p;
        while (*q && *q != '/')
            q++;
        size_t n = (size_t)(q - p);
        if (n == 0 || (n == 1 && p[0] == '.')) {
            // 何もしない
        } else if (n == 2 && p[0] == '.' && p[1] == '.') {
            while (len > 0 && buf[len - 1] != '/')
                len--;
            if (len > 0)
                len--;  // 区切りも
        } else {
            if (len + 1 + n + 1 > sizeof(buf)) {
                errno = ENAMETOOLONG;
                return nullptr;
            }
            buf[len++] = '/';
            memcpy(buf + len, p, n);
            len += n;
        }
        p = q;
    }
    if (len == 0)
        buf[len++] = '/';
    buf[len] = '\0';
    struct stat st;
    if (stat(buf, &st) != 0)
        return nullptr;
    if (!resolved && !(resolved = malloc(len + 1))) {
        errno = ENOMEM;
        return nullptr;
    }
    memcpy(resolved, buf, len + 1);
    return resolved;
}

// pathconf・fpathconf: glibc と同じ考えの値。picolibc のものは、POSIX が求める最小の値（ファイル名 14 文字、パス 255 文字）を
// 返すので、それでバッファを取るプログラムがあふれる（2026-12-27）
long pathconf(const char *path, int name)
{
    if (!path || !*path) {
        errno = ENOENT;
        return -1;
    }
    switch (name) {
    case _PC_NAME_MAX:
    case _PC_MAX_CANON:
    case _PC_MAX_INPUT:
        return 255;
    case _PC_PATH_MAX:
        return PATH_MAX;
    case _PC_PIPE_BUF:
        return 4096;            // os/libc/pipe.c の PIPE_ATOMIC
    case _PC_LINK_MAX:          // FAT にリンクはない
    case _PC_CHOWN_RESTRICTED:
    case _PC_NO_TRUNC:
        return 1;
    case _PC_FILESIZEBITS:
        return 33;              // 4GB まで
    case _PC_VDISABLE:
    case _PC_2_SYMLINKS:
        return 0;
    case _PC_REC_INCR_XFER_SIZE:
    case _PC_REC_MAX_XFER_SIZE:
    case _PC_REC_MIN_XFER_SIZE:
    case _PC_REC_XFER_ALIGN:
    case _PC_ALLOC_SIZE_MIN:
    case _PC_SYMLINK_MAX:
    case _PC_ASYNC_IO:
    case _PC_PRIO_IO:
    case _PC_SYNC_IO:
        return -1;              // 決まった値がない（errno は変えない）
    }
    errno = EINVAL;
    return -1;
}

long fpathconf(int fd, int name)
{
    struct stat st;
    return fstat(fd, &st) < 0 ? -1 : pathconf(".", name);
}
