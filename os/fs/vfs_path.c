// パスの操作: stat・消す・名前を変える・フォルダ・カレントディレクトリ（日時・属性は vfs_attr.c）

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "vfs_int.h"

// picolibc の FILE のバッファの大きさ（picolibc は fstat-bufsiz で st_blksize を使う）。
// 大きくすると、FatFs が複数のセクタをまとめて読み書きでき、VFS の呼び出しの回数も減る
// （複数のコアが同時にファイルを読むとき、VFS のロックを待つ時間が減る）
#define VFS_BLKSIZE         16384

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

// キャッシュにあるファイルの日時。覚えたときに UNIX 時間に直すと、起動の直後（タイムゾーンが決まる前）に読んだものが
// 9 時間ずれたままになる（2026-12-27）
static time_t fc_mtime(const struct fcache *c)
{
    return fat_time((WORD)(c->stamp >> 16), (WORD)c->stamp);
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
    fill_stat(st, f->fc ? f->fc->size : f_size(&f->fil), false, f->fc ? fc_mtime(f->fc) : 0, f->ino);
    return 0;
}

// キャッシュだけで答えられる stat（vfs_fc_lock の中で）。0、-1（errno）、-2（わからない）
static int stat_cached_locked(const char *key, struct stat *st)
{
    struct fcache *c = fc_find(key);
    if (c) {
        fill_stat(st, c->size, false, fc_mtime(c), ino_of(key));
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
    char key[FCACHE_PATH];
    bool have_key = vfs_make_key(path, key);
    // ルートディレクトリは f_stat で調べられない。書き方は "/" だけではない（/ での "."・".."、"//"、"/etc/.." も）
    if (!*path || (have_key && strcmp(key, "/") == 0)) {
        fill_stat(st, 0, true, 0, ino_of("/"));
        return 0;
    }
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

int rmdir(const char *path)
{
    return unlink(path);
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

int stat(const char *restrict path, struct stat *restrict st)
{
    if (memfile_path(path))
        return memfile_stat(path, st);
    if (vfs_dev_kind(path) || is_dev_tty(path)) {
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
    if (memfile_path(path))
        return memfile_unlink(path);
    klock_acquire(&vfs_lock);
    fc_invalidate(path);
    FRESULT r = f_unlink(path);
    vfs_unlock();
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

// POSIX と同じく、行き先がファイルならそれを置き換える（FatFs の f_rename は行き先があると FR_EXIST）。
// 消すのと名前を変えるのは VFS のロックの中で続けて行うので、ほかのコアからは置き換わったように見える。
// 行き先がディレクトリなら、置き換えずに失敗する
int rename(const char *from, const char *to)
{
    if (memfile_path(from) || memfile_path(to)) {
        errno = EXDEV;
        return -1;
    }
    klock_acquire(&vfs_lock);
    fc_invalidate(from);
    fc_invalidate(to);
    neg_forget(to, false);
    FILINFO fi;
    FRESULT r = f_rename(from, to);
    if (r == FR_OK && f_stat(to, &fi) == FR_OK && (fi.fattrib & AM_DIR)) {
        neg_forget(to, true);
        fc_invalidate_under(from);
        fc_invalidate_under(to);    // 「ない」と覚えていた下のパスが、あることになる
    }
    if (r == FR_EXIST) {
        if (f_stat(to, &fi) == FR_OK && !(fi.fattrib & AM_DIR) && f_stat(from, &fi) == FR_OK &&
            !(fi.fattrib & AM_DIR) && f_unlink(to) == FR_OK)
            r = f_rename(from, to);
    }
    vfs_unlock();
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

int mkdir(const char *path, mode_t mode)
{
    (void)mode;
    klock_acquire(&vfs_lock);
    neg_forget(path, false);
    FRESULT r = f_mkdir(path);
    int ret = r == FR_OK ? 0 : vfs_set_errno_create(r);
    vfs_unlock();
    return ret;
}

int chdir(const char *path)
{
    klock_acquire(&vfs_lock);
    FRESULT r = f_chdir(path);
    char buf[sizeof(cwd)];
    if (r == FR_OK && f_getcwd(buf, sizeof(buf)) == FR_OK) {
        FC_LOCK();
        strcpy(cwd, buf);
        FC_UNLOCK();
    }
    vfs_unlock();
    return r == FR_OK ? 0 : vfs_set_errno(r);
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
