// ファイルの日時・属性・持ち主・空きの量（stat・utime・fatattr・df など）

#include <errno.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utime.h>
#include <unistd.h>
#include "../kernel/clock.h"
#include "../kernel/lock.h"
#include "../libc/pipe_os.h"
#include "../libc/socket_os.h"
#include "vfs_int.h"

// picolibc の time.h は POSIX のときだけ宣言する（カーネルは -std=c23）
struct tm *localtime_r(const time_t *restrict t, struct tm *restrict tm);

// FatFs の日時（地方時。FILINFO の fdate・ftime）を UNIX 時間に（タイムゾーンは TZ。os/kernel/clock.c）
time_t fat_time(WORD fdate, WORD ftime)
{
    struct tm tm = {
        .tm_year = (fdate >> 9) + 80, .tm_mon = ((fdate >> 5) & 15) - 1, .tm_mday = fdate & 31,
        .tm_hour = ftime >> 11, .tm_min = (ftime >> 5) & 63, .tm_sec = (ftime & 31) * 2, .tm_isdst = 0,
    };
    return fdate ? mktime(&tm) : 0;
}

// UNIX 時間を FAT の日時（fdate << 16 | ftime）に。FAT が持てるのは 1980〜2107 年。範囲の外は端に寄せる（Linux の
// vfat と同じ。前は年の欄が回り込み、1970 年が 2098 年になった。2026-11-21、QuickJS の test_std）
static DWORD pack_time(time_t t)
{
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_year < 80)
        tm = (struct tm){.tm_year = 80, .tm_mday = 1};
    else if (tm.tm_year > 207)
        tm = (struct tm){.tm_year = 207, .tm_mon = 11, .tm_mday = 31, .tm_hour = 23, .tm_min = 59, .tm_sec = 58};
    return (DWORD)(tm.tm_year - 80) << 25 | (DWORD)(tm.tm_mon + 1) << 21 | (DWORD)tm.tm_mday << 16 |
           (DWORD)tm.tm_hour << 11 | (DWORD)tm.tm_min << 5 | (DWORD)(tm.tm_sec / 2);
}

// FatFs が書くファイルの日時（FF_FS_NORTC 0）。日時が設定されるまでは 2026-01-01 00:00:00 の固定
// （今までの FF_FS_NORTC 1 と同じ。QEMU の検証の結果が変わらないように）
DWORD get_fattime(void)
{
    if (!clock_approx())
        return (DWORD)(2026 - 1980) << 25 | 1 << 21 | 1 << 16;
    time_t t = (time_t)(clock_realtime_us() / 1000000);
    return pack_time(t);
}

uint32_t vfs_now_stamp(void)
{
    return get_fattime();
}

// ファイルの大きさと FAT の生の日時（fdate << 16 | ftime。地方時の 2 秒刻み。TZ で換算しないので、TZ を変えても
// 変わらない）。コンパイルのキャッシュが、中身を読まずに確かめるのに使う（os/slimcc/cache.c。2026-11-21）。
// ファイルのキャッシュに載っていれば SD カードを読まない。ふつうのファイルでなければ false
bool vfs_file_stamp(const char *path, uint64_t *size, uint32_t *stamp)
{
    char key[FCACHE_PATH];
    if (!vfs_make_key(path, key))
        return false;
    FC_LOCK();
    struct fcache *c = fc_find(key);
    bool hit = c && c->stamp;
    if (hit) {
        *size = c->size;
        *stamp = c->stamp;
    }
    bool missing = !c && neg_has(key);
    FC_UNLOCK();
    if (hit)
        return true;
    if (missing)
        return false;
    FILINFO info;
    klock_acquire(&vfs_lock);
    FRESULT r = f_stat(path, &info);
    vfs_unlock();
    if (r != FR_OK || (info.fattrib & AM_DIR))
        return false;
    *size = info.fsize;
    *stamp = (uint32_t)info.fdate << 16 | info.ftime;
    return true;
}

// chmod・fchmod・chown・fchown: FAT にはファイルの持ち主と許可の印がない。ファイルがあれば何もせずに成功する
// （Linux の vfat の quiet と同じ。SQLite は新しい控えのファイルを本体と同じ許可にしようとする）。
// 読み出し専用の属性は fatattr（monocs_fat_attr）で
int chmod(const char *path, mode_t mode)
{
    (void)mode;
    struct stat st;
    return stat(path, &st);
}

int fchmod(int fd, mode_t mode)
{
    (void)mode;
    struct stat st;
    return fstat(fd, &st);
}

int chown(const char *path, uid_t owner, gid_t group)
{
    (void)owner;
    (void)group;
    struct stat st;
    return stat(path, &st);
}

int fchown(int fd, uid_t owner, gid_t group)
{
    (void)owner;
    (void)group;
    struct stat st;
    return fstat(fd, &st);
}

// ファイルの日時を変える（times が NULL なら今。FatFs の f_utime。FAT は書き換えた日時だけを持つ）
int utime(const char *path, const struct utimbuf *times)
{
    DWORD t = times ? pack_time(times->modtime) : get_fattime();
    FILINFO fno = {.fdate = (WORD)(t >> 16), .ftime = (WORD)t};
    klock_acquire(&vfs_lock);
    fc_invalidate(path);    // ファイルのキャッシュは日時も持つ
    FRESULT r = f_utime(path, &fno);
    vfs_unlock();
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

int vfs_fd_path_for_utime(int fd, char *out, size_t size)
{
    fd = vfs_fd_slot(fd);
    if (fd >= 0 && fd < FD_CONSOLE_COUNT)
        return 1;
    if (socket_is_fd(fd) || pipe_is_fd(fd)) {
        errno = EINVAL;
        return -1;
    }
    if (null_fd(fd))
        return 1;
    klock_acquire(&vfs_lock);
    struct vfs_file *f = vfs_get_file(fd);
    int r = -1;
    if (f) {
        size_t l = strlen(f->key);
        if (l == 0 || l + 1 > size) {
            errno = ENAMETOOLONG;
        } else {
            FRESULT fr = FR_OK;
            if (!f->fc && !f->dir && (f->fil.flag & FA_WRITE))
                fr = f_sync(&f->fil);
            if (fr != FR_OK) {
                vfs_set_errno(fr);
            } else {
                memcpy(out, f->key, l + 1);
                r = 0;
            }
        }
    }
    vfs_unlock();
    return r;
}

// FAT の属性（MONOCS_FAT_*: 読み出し専用 1、隠し 2、システム 4、アーカイブ 32。FatFs の AM_* と同じ値）を
// set で立て、clear で消す（両方 0 なら読むだけ）。今の属性を返す。だめなら -1（errno）
int monocs_fat_attr(const char *path, int set, int clear)
{
    const int mask = AM_RDO | AM_HID | AM_SYS | AM_ARC;
    klock_acquire(&vfs_lock);
    FILINFO fno;
    FRESULT r = f_stat(path, &fno);
    if (r == FR_OK && ((set | clear) & mask)) {
        BYTE attr = (BYTE)((fno.fattrib | (set & mask)) & ~(clear & mask));
        r = f_chmod(path, attr, (BYTE)mask);
        if (r == FR_OK)
            r = f_stat(path, &fno);
    }
    vfs_unlock();
    return r == FR_OK ? fno.fattrib & (mask | AM_DIR) : vfs_set_errno(r);
}

// 大きさと空き（SD カードの FAT の区画。どのパスでも同じ）
int statvfs(const char *restrict path, struct statvfs *restrict buf)
{
    (void)path;
    klock_acquire(&vfs_lock);
    DWORD nfree;
    FATFS *fs;
    FRESULT r = f_getfree("", &nfree, &fs);
    vfs_unlock();
    if (r != FR_OK)
        return vfs_set_errno(r);
    memset(buf, 0, sizeof(*buf));
    buf->f_bsize = buf->f_frsize = (unsigned long)fs->csize * FF_MAX_SS;
    buf->f_blocks = fs->n_fatent - 2;
    buf->f_bfree = buf->f_bavail = nfree;
    buf->f_namemax = FF_MAX_LFN;
    return 0;
}
