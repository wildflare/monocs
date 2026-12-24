// パスの操作: stat・消す・名前を変える・フォルダ・日時・属性・カレントディレクトリ

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/statvfs.h>
#include <sys/utime.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../kernel/clock.h"
#include "../libc/socket_os.h"
#include "../libc/pipe_os.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "vfs_int.h"

// picolibc の FILE のバッファの大きさ（picolibc は fstat-bufsiz で st_blksize を使う）。
// 大きくすると、FatFs が複数のセクタをまとめて読み書きでき、VFS の呼び出しの回数も減る
// （複数のコアが同時にファイルを読むとき、VFS のロックを待つ時間が減る）
#define VFS_BLKSIZE         16384
// picolibc の time.h は POSIX のときだけ宣言する（カーネルは -std=c23）
struct tm *localtime_r(const time_t *restrict t, struct tm *restrict tm);

// FatFs のカレントディレクトリの写し（vfs_make_key が使う。f_getcwd は FatFs なので vfs_lock が要るため）。
// 書き換えるのは vfs_lock と vfs_fc_lock の両方を持つときだけなので、どちらかを持てば読める
static char cwd[FCACHE_PATH * 2] = "/";
static struct {
    bool used;
    int owner;              // 開いたもの（0 = アプリ・カーネル、1〜 = サービス。os/kernel/svc.c）
    DIR dir;
} dirs[VFS_MAX_DIRS];

// path を絶対パスにし、"." と ".." を除き、小文字にそろえる。長すぎたら false
bool vfs_make_key(const char *path, char *key)
{
    char buf[FCACHE_PATH * 2];
    size_t n = 0;
    if (path[0] != '/') {
        n = strlen(cwd);
        memcpy(buf, cwd, n);
    }
    int w = snprintf(buf + n, sizeof(buf) - n, "/%s", path);
    if (w < 0 || (size_t)w >= sizeof(buf) - n)
        return false;

    size_t k = 0;
    for (char *p = buf; *p;) {
        while (*p == '/')
            p++;
        char *e = p;
        while (*e && *e != '/')
            e++;
        size_t len = e - p;
        if (len == 0 || (len == 1 && p[0] == '.')) {
            // 何もしない
        } else if (len == 2 && p[0] == '.' && p[1] == '.') {
            while (k > 0 && key[k - 1] != '/')
                k--;
            if (k > 0)
                k--;
        } else {
            if (k + 1 + len >= FCACHE_PATH)
                return false;
            key[k++] = '/';
            for (size_t i = 0; i < len; i++)
                key[k++] = (char)tolower((unsigned char)p[i]);
        }
        p = e;
    }
    if (k == 0)
        key[k++] = '/';
    key[k] = '\0';
    return true;
}

// stat の st_ino: FAT には i ノードの番号がないので、鍵（絶対パス、小文字）のハッシュにする（0 にはしない）。
// SQLite は (st_dev, st_ino) で同じファイルかを決める（前はすべて 0 で、どのファイルも同じに見えた。2026-11-20）。
// 名前を変えると番号も変わる（Linux と違う）
uint32_t ino_of(const char *key)
{
    return fc_hash(key) | 1;
}

// FatFs の日時（地方時。FILINFO の fdate・ftime）を UNIX 時間に（タイムゾーンは TZ。os/kernel/clock.c）
time_t fat_time(WORD fdate, WORD ftime)
{
    struct tm tm = {
        .tm_year = (fdate >> 9) + 80, .tm_mon = ((fdate >> 5) & 15) - 1, .tm_mday = fdate & 31,
        .tm_hour = ftime >> 11, .tm_min = (ftime >> 5) & 63, .tm_sec = (ftime & 31) * 2, .tm_isdst = 0,
    };
    return fdate ? mktime(&tm) : 0;
}

// FatFs が書くファイルの日時（FF_FS_NORTC 0）。日時が設定されるまでは 2026-01-01 00:00:00 の固定
// （今までの FF_FS_NORTC 1 と同じ。QEMU の検証の結果が変わらないように）
DWORD get_fattime(void)
{
    if (!clock_approx())
        return (DWORD)(2026 - 1980) << 25 | 1 << 21 | 1 << 16;
    time_t t = (time_t)(clock_realtime_us() / 1000000);
    struct tm tm;
    localtime_r(&t, &tm);
    return (DWORD)(tm.tm_year - 80) << 25 | (DWORD)(tm.tm_mon + 1) << 21 | (DWORD)tm.tm_mday << 16 |
           (DWORD)tm.tm_hour << 11 | (DWORD)tm.tm_min << 5 | (DWORD)(tm.tm_sec / 2);
}

uint32_t vfs_now_stamp(void)
{
    return get_fattime();
}

static void fill_stat(struct stat *st, FSIZE_t size, bool is_dir, time_t mtime, uint32_t ino)
{
    memset(st, 0, sizeof(*st));
    st->st_dev = 1;
    st->st_ino = ino;
    st->st_mtime = st->st_ctime = st->st_atime = mtime;
    st->st_mode = is_dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st->st_nlink = 1;
    st->st_size = size;
    st->st_blksize = VFS_BLKSIZE; // picolibc の FILE のバッファの大きさ（fstat-bufsiz）
    // 512 バイトの数。FAT はクラスタ（今のカードは 4KB）ごとに使うので、クラスタに切り上げる（Linux の vfat と同じ。
    // du が SD カードで実際に使っている量を出す。2026-11-27）。csize はマウントの後は変わらない
    uint32_t cluster = vfs_mounted && vfs_fatfs.csize ? (uint32_t)vfs_fatfs.csize * FF_MAX_SS : 512;
    st->st_blocks = (blkcnt_t)((size + cluster - 1) / cluster * (cluster / 512));
}

int fstat_unlocked(int fd, struct stat *st)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT) {
        memset(st, 0, sizeof(*st));
        st->st_mode = S_IFCHR | 0666;
        return 0;
    }
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    fill_stat(st, f->fc ? f->fc->size : f_size(&f->fil), false, f->fc ? f->fc->mtime : 0, f->ino);
    return 0;
}

// キャッシュだけで答えられる stat（vfs_fc_lock の中で）。0、-1（errno）、-2（わからない）
static int stat_cached_locked(const char *key, struct stat *st)
{
    struct fcache *c = fc_find(key);
    if (c) {
        fill_stat(st, c->size, false, c->mtime, ino_of(key));
        return 0;
    }
    if (neg_has(key)) {
        errno = ENOENT;
        return -1;
    }
    return -2;
}

static int stat_unlocked(const char *restrict path, struct stat *restrict st)
{
    // ルートディレクトリは f_stat で調べられない
    if (strcmp(path, "/") == 0 || strcmp(path, "") == 0) {
        fill_stat(st, 0, true, 0, ino_of("/"));
        return 0;
    }
    char key[FCACHE_PATH];
    bool have_key = vfs_make_key(path, key);
    // キャッシュ（stat が vfs_lock を取る前にも調べている。待つ間にほかのコアが入れたかもしれない）
    if (have_key) {
        FC_LOCK();
        int r = stat_cached_locked(key, st);
        FC_UNLOCK();
        if (r != -2)
            return r;
    }
    if (have_key)
        vfs_sync_writers(key);      // 書いている途中のファイルの大きさも、今のものに
    FILINFO info;
    FRESULT r = f_stat(path, &info);
    if (r != FR_OK) {
        if (have_key && (r == FR_NO_FILE || r == FR_NO_PATH))
            neg_add(key);
        return vfs_set_errno(r);
    }
    fill_stat(st, info.fsize, (info.fattrib & AM_DIR) != 0, fat_time(info.fdate, info.ftime),
              have_key ? ino_of(key) : 0);
    return 0;
}

static int unlink_unlocked(const char *path)
{
    fc_invalidate(path);
    FRESULT r = f_unlink(path);
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

int rmdir(const char *path)
{
    return unlink(path);
}

// POSIX と同じく、行き先がファイルならそれを置き換える（FatFs の f_rename は行き先があると FR_EXIST）。
// 消すのと名前を変えるのは VFS のロックの中で続けて行うので、ほかのコアからは置き換わったように見える。
// 行き先がディレクトリなら、置き換えずに失敗する
static int rename_unlocked(const char *from, const char *to)
{
    fc_invalidate(from);
    fc_invalidate(to);
    neg_forget(to);
    FRESULT r = f_rename(from, to);
    if (r == FR_EXIST) {
        FILINFO fi;
        if (f_stat(to, &fi) == FR_OK && !(fi.fattrib & AM_DIR) && f_stat(from, &fi) == FR_OK &&
            !(fi.fattrib & AM_DIR) && f_unlink(to) == FR_OK)
            r = f_rename(from, to);
    }
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

static int mkdir_unlocked(const char *path, mode_t mode)
{
    (void)mode;
    neg_forget(path);
    FRESULT r = f_mkdir(path);
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

static int chdir_unlocked(const char *path)
{
    FRESULT r = f_chdir(path);
    if (r != FR_OK)
        return vfs_set_errno(r);
    char buf[sizeof(cwd)];
    if (f_getcwd(buf, sizeof(buf)) == FR_OK) {
        FC_LOCK();
        strcpy(cwd, buf);
        FC_UNLOCK();
    }
    return 0;
}

static int vfs_dir_open_unlocked(const char *path)
{
    for (int h = 0; h < VFS_MAX_DIRS; h++) {
        if (dirs[h].used)
            continue;
        FRESULT r = f_opendir(&dirs[h].dir, path);
        if (r != FR_OK)
            return vfs_set_errno(r);
        dirs[h].used = true;
        dirs[h].owner = svc_owner();
        return h;
    }
    errno = EMFILE;
    return -1;
}

static int vfs_dir_read_unlocked(int handle, char *name, size_t size, bool *is_dir, bool *hidden)
{
    if (handle < 0 || handle >= VFS_MAX_DIRS || !dirs[handle].used) {
        errno = EBADF;
        return -1;
    }
    FILINFO info;
    FRESULT r = f_readdir(&dirs[handle].dir, &info);
    if (r != FR_OK)
        return vfs_set_errno(r);
    if (info.fname[0] == '\0')
        return 0;
    strncpy(name, info.fname, size - 1);
    name[size - 1] = '\0';
    *is_dir = (info.fattrib & AM_DIR) != 0;
    *hidden = (info.fattrib & AM_HID) != 0;
    return 1;
}

static int vfs_dir_close_unlocked(int handle)
{
    if (handle < 0 || handle >= VFS_MAX_DIRS || !dirs[handle].used) {
        errno = EBADF;
        return -1;
    }
    dirs[handle].used = false;
    FRESULT r = f_closedir(&dirs[handle].dir);
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

void dirs_close_owner_unlocked(int owner)
{
    for (int h = 0; h < VFS_MAX_DIRS; h++) {
        if (dirs[h].used && dirs[h].owner == owner) {
            dirs[h].used = false;
            f_closedir(&dirs[h].dir);
        }
    }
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

int stat(const char *restrict path, struct stat *restrict st)
{
    if (vfs_is_dev_null(path) || is_dev_tty(path)) {
        null_stat(st);
        return 0;
    }
    // キャッシュで答えられれば vfs_lock を取らない
    if (strcmp(path, "/") && strcmp(path, "")) {
        char key[FCACHE_PATH];
        FC_LOCK();
        int r = vfs_make_key(path, key) ? stat_cached_locked(key, st) : -2;
        FC_UNLOCK();
        if (r != -2)
            return r;
    }
    klock_acquire(&vfs_lock);
    int r = stat_unlocked(path, st);
    vfs_unlock();
    return r;
}

int unlink(const char *path)
{
    klock_acquire(&vfs_lock);
    int r = unlink_unlocked(path);
    vfs_unlock();
    return r;
}

int rename(const char *from, const char *to)
{
    klock_acquire(&vfs_lock);
    int r = rename_unlocked(from, to);
    vfs_unlock();
    return r;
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
    DWORD t = get_fattime();
    if (times) {
        struct tm tm;
        localtime_r(&times->modtime, &tm);
        // FAT が持てるのは 1980〜2107 年。範囲の外は端に寄せる（Linux の vfat と同じ。前は年の欄が回り込み、
        // 1970 年が 2098 年になった。2026-11-21、QuickJS の test_std）
        if (tm.tm_year < 80)
            tm = (struct tm){.tm_year = 80, .tm_mday = 1};
        else if (tm.tm_year > 207)
            tm = (struct tm){.tm_year = 207, .tm_mon = 11, .tm_mday = 31, .tm_hour = 23, .tm_min = 59, .tm_sec = 58};
        t = (DWORD)(tm.tm_year - 80) << 25 | (DWORD)(tm.tm_mon + 1) << 21 | (DWORD)tm.tm_mday << 16 |
            (DWORD)tm.tm_hour << 11 | (DWORD)tm.tm_min << 5 | (DWORD)(tm.tm_sec / 2);
    }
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

int mkdir(const char *path, mode_t mode)
{
    klock_acquire(&vfs_lock);
    int r = mkdir_unlocked(path, mode);
    vfs_unlock();
    return r;
}

int chdir(const char *path)
{
    klock_acquire(&vfs_lock);
    int r = chdir_unlocked(path);
    vfs_unlock();
    return r;
}

char *getcwd(char *buf, size_t size)
{
    // 写しから返す（vfs_lock を取らない。realpath がヘッダーを開くたびに呼ぶ）
    FC_LOCK();
    size_t n = strlen(cwd);
    bool ok = buf && n < size;
    if (ok)
        memcpy(buf, cwd, n + 1);
    FC_UNLOCK();
    if (!ok) {
        errno = buf ? ERANGE : EINVAL;
        return nullptr;
    }
    return buf;
}

int vfs_dir_open(const char *path)
{
    klock_acquire(&vfs_lock);
    int r = vfs_dir_open_unlocked(path);
    vfs_unlock();
    return r;
}

int vfs_dir_read(int handle, char *name, size_t size, bool *is_dir, bool *hidden)
{
    klock_acquire(&vfs_lock);
    int r = vfs_dir_read_unlocked(handle, name, size, is_dir, hidden);
    vfs_unlock();
    return r;
}

int vfs_dir_close(int handle)
{
    klock_acquire(&vfs_lock);
    int r = vfs_dir_close_unlocked(handle);
    vfs_unlock();
    return r;
}
