// opendir/readdir/closedir（picolibc の DIR 型の上に、vfs_dir_* をかぶせる）
// DIR.fd に vfs のディレクトリ番号を入れる。
// Linux と同じく、最初に「.」と「..」を返す（FAT のサブフォルダの . と .. は FatFs が飛ばし、ルートにはない。
// Linux のプログラムは、親へ移る項目として .. があることを前提にすることがある。2026-11-14）。
// DIR.offset に、返した「.」「..」の数を持つ（picolibc の readdir 用で、ここでは使わない）

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../fs/vfs.h"
#include "posix.h"

// dirfd（2026-11-27、fd の fstatat(dirfd(d), 名前)）: Monocs の DIR はファイルの fd を持たないので、dirfd は
// DIRFD_BASE + フォルダの番号を返し、開いたフォルダの絶対パスを番号ごとに覚える（opendir で書き、closedir で消す）。
// その値は fstatat・utimensat などの *at の関数にだけ使える（read・fchdir などには使えない）
#define DIRFD_BASE      0x4000
#define DIRFD_PATH      512
static char dir_path[VFS_MAX_DIRS][DIRFD_PATH];

DIR *opendir(const char *path)
{
    DIR *d = malloc(sizeof(*d));
    if (!d) {
        errno = ENOMEM;
        return nullptr;
    }
    d->fd = vfs_dir_open(path);
    if (d->fd < 0) {
        free(d);
        return nullptr;
    }
    d->offset = 0;
    d->count = 0;       // telldir の位置（返した数。picolibc の DIR の count を使う）
    if (d->fd >= 0 && d->fd < VFS_MAX_DIRS && !realpath(path, dir_path[d->fd]))
        dir_path[d->fd][0] = '\0';
    return d;
}

struct dirent *readdir(DIR *d)
{
    if (d->offset < 2) {
        snprintf(d->dirent.d_name, sizeof(d->dirent.d_name), "%s", d->offset == 0 ? "." : "..");
        d->offset++;
        d->buf[0] = false;
        d->dirent.d_ino = 0;
        d->dirent.d_type = DT_DIR;
        d->count++;
        return &d->dirent;
    }
    bool is_dir, hidden;
    if (vfs_dir_read(d->fd, d->dirent.d_name, sizeof(d->dirent.d_name), &is_dir, &hidden) <= 0)
        return nullptr;
    d->buf[0] = hidden;     // monocs_dirent_hidden（DIR の buf は picolibc の readdir 用で、ここでは使わない）
    d->dirent.d_ino = 0;
    d->dirent.d_type = is_dir ? DT_DIR : DT_REG;
    d->count++;
    return &d->dirent;
}

// rewinddir・telldir・seekdir（2026-12-04。gnulib・nano）: 位置は返した数（「.」「..」を含む）。rewinddir は開き直す。
// seekdir は開き直して、その数だけ読み飛ばす
void rewinddir(DIR *d)
{
    if (!d || d->fd < 0 || d->fd >= VFS_MAX_DIRS || !dir_path[d->fd][0])
        return;
    char path[DIRFD_PATH];
    snprintf(path, sizeof path, "%s", dir_path[d->fd]);
    dir_path[d->fd][0] = '\0';
    vfs_dir_close(d->fd);
    d->fd = vfs_dir_open(path);
    d->offset = 0;
    d->count = 0;
    if (d->fd >= 0 && d->fd < VFS_MAX_DIRS)
        snprintf(dir_path[d->fd], DIRFD_PATH, "%s", path);
}

long telldir(DIR *d)
{
    return d ? (long)d->count : -1;
}

void seekdir(DIR *d, long loc)
{
    rewinddir(d);
    while (d && d->fd >= 0 && (long)d->count < loc && readdir(d))
        ;
}

// 最後に readdir が返したものに、FAT の隠し属性が付いているか（ls が「.」で始まる名前と同じく隠す。
// Linux の vfat は隠し属性を見ないが、Monocs は Windows と同じく隠す。System Volume Information など）
bool monocs_dirent_hidden(void *dir)
{
    DIR *d = dir;
    return d && d->buf[0];
}

int closedir(DIR *d)
{
    if (d->fd >= 0 && d->fd < VFS_MAX_DIRS)
        dir_path[d->fd][0] = '\0';
    int r = vfs_dir_close(d->fd);
    free(d);
    return r;
}

int dirfd(DIR *d)
{
    if (!d || d->fd < 0 || d->fd >= VFS_MAX_DIRS) {
        errno = EINVAL;
        return -1;
    }
    return DIRFD_BASE + d->fd;
}

// fchdir: dirfd の値か、open で開いたフォルダの fd（2026-12-18 から）のフォルダへ chdir する（2026-12-04。gnulib は
// これがないと opendir・open・close を丸ごと包もうとする）
int fchdir(int fd)
{
    const char *opened = vfs_fd_dir_path(fd);
    if (opened)
        return chdir(opened);
    int h = fd - DIRFD_BASE;
    if (h < 0 || h >= VFS_MAX_DIRS || !dir_path[h][0]) {
        errno = fd >= 0 && fd < DIRFD_BASE ? ENOTDIR : EBADF;
        return -1;
    }
    return chdir(dir_path[h]);
}

// *at の関数のパス: path が / で始まるか dfd が AT_FDCWD ならそのまま、dirfd の値ならそのフォルダからのパスを out に
// 作る。だめなら NULL（errno。ほかの fd は ENOTDIR、知らない値は EBADF。Linux と同じ）
const char *posix_at_path(int dfd, const char *path, char *out, size_t size)
{
    if (!path) {
        errno = EFAULT;
        return nullptr;
    }
    if (path[0] == '/' || dfd == AT_FDCWD)
        return path;
    const char *opened = vfs_fd_dir_path(dfd);  // open で開いたフォルダの fd（2026-12-18）
    if (opened) {
        if (path[0] == '\0') {
            errno = ENOENT;
            return nullptr;
        }
        if (snprintf(out, size, "%s/%s", opened, path) >= (int)size) {
            errno = ENAMETOOLONG;
            return nullptr;
        }
        return out;
    }
    int h = dfd - DIRFD_BASE;
    if (h < 0 || h >= VFS_MAX_DIRS || !dir_path[h][0]) {
        errno = dfd >= 0 && dfd < DIRFD_BASE ? ENOTDIR : EBADF;
        return nullptr;
    }
    if (path[0] == '\0') {     // AT_EMPTY_PATH なしの空のパスは ENOENT（Linux と同じ）
        errno = ENOENT;
        return nullptr;
    }
    size_t a = strlen(dir_path[h]), b = strlen(path);
    if (a + 1 + b + 1 > size) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    memcpy(out, dir_path[h], a);
    size_t k = a;
    if (k == 0 || out[k - 1] != '/')
        out[k++] = '/';
    memcpy(out + k, path, b + 1);
    return out;
}

// FAT にはシンボリックリンクがないので、AT_SYMLINK_NOFOLLOW でも stat と同じ
int fstatat(int dfd, const char *restrict path, struct stat *restrict st, int flags)
{
    (void)flags;
    char buf[DIRFD_PATH * 2];
    const char *p = posix_at_path(dfd, path, buf, sizeof(buf));
    return p ? stat(p, st) : -1;
}

// scandir・alphasort・versionsort（POSIX と glibc。2026-12-13。Telescope のフォルダの一覧）: フォルダの項目を filter で
// 選び、compar で並べた配列を返す（項目も配列も malloc。呼んだ側が free する。glibc と同じ）。. と .. も入る
int scandir(const char *path, struct dirent ***out, int (*filter)(const struct dirent *),
            int (*compar)(const struct dirent **, const struct dirent **))
{
    DIR *d = opendir(path);
    if (!d)
        return -1;
    struct dirent **list = nullptr, *e;
    size_t n = 0, cap = 0;
    int saved = errno;
    errno = 0;
    while ((e = readdir(d))) {
        if (filter && !filter(e))
            continue;
        if (n == cap) {
            size_t nc = cap ? cap * 2 : 16;
            struct dirent **nl = realloc(list, nc * sizeof *nl);
            if (!nl)
                goto fail;
            list = nl;
            cap = nc;
        }
        struct dirent *c = malloc(sizeof *c);
        if (!c)
            goto fail;
        memcpy(c, e, sizeof *c);
        list[n++] = c;
        errno = 0;
    }
    if (errno)
        goto fail;
    closedir(d);
    if (compar && n > 1)
        qsort(list, n, sizeof *list, (int (*)(const void *, const void *))compar);
    errno = saved;
    *out = list;
    return (int)n;
fail: {
        int e2 = errno ? errno : ENOMEM;
        for (size_t i = 0; i < n; i++)
            free(list[i]);
        free(list);
        closedir(d);
        errno = e2;
        return -1;
    }
}

int alphasort(const struct dirent **a, const struct dirent **b)
{
    return strcoll((*a)->d_name, (*b)->d_name);
}

int versionsort(const struct dirent **a, const struct dirent **b)
{
    return strverscmp((*a)->d_name, (*b)->d_name);
}
