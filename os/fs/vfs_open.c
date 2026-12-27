// ファイルを開く・閉じる（vfs_lock の中で呼ぶ *_unlocked と、キャッシュだけの速い道）

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include "../kernel/lock.h"
#include "writeback.h"
#include "vfs_int.h"

// キャッシュだけで答えられる open（vfs_fc_lock の中で）。fd、-1（errno）、-2（キャッシュにない）
int open_cached_locked(const char *key)
{
    if (neg_has(key)) {
        errno = ENOENT;
        return -1;
    }
    struct fcache *c = fc_find(key);
    if (!c)
        return -2;
    int fd = slot_alloc_locked();
    if (fd < 0) {
        errno = EMFILE;
        return -1;
    }
    fc_hits++;
    c->refs++;
    vfs_files[fd].fc = c;
    vfs_files[fd].ino = ino_of(key);    // open の速い道（vfs_lock なし）もここを通る
    strcpy(vfs_files[fd].key, key);
    return fd;
}

// 読み出し専用で、キャッシュに使えるか（key に鍵）
bool open_cacheable(const char *path, int flags, char *key)
{
    return (flags & O_ACCMODE) == O_RDONLY && !(flags & (O_CREAT | O_TRUNC)) && vfs_make_key(path, key);
}

// open の flags → f_open の mode
static BYTE open_mode(int flags)
{
    BYTE mode;
    switch (flags & O_ACCMODE) {
    case O_RDONLY:  mode = FA_READ; break;
    case O_WRONLY:  mode = FA_WRITE; break;
    default:        mode = FA_READ | FA_WRITE; break;
    }
    if (!(flags & O_CREAT))
        return mode | FA_OPEN_EXISTING;
    if (flags & O_EXCL)
        return mode | FA_CREATE_NEW;
    return mode | (flags & O_TRUNC ? FA_CREATE_ALWAYS : FA_OPEN_ALWAYS);
}

static bool is_folder(const char *path)
{
    DIR dp;
    if (f_opendir(&dp, path) != FR_OK)
        return false;
    f_closedir(&dp);
    return true;
}

// 枠 fd をフォルダの fd にする。読み出し専用のときだけ（Linux と同じ。2026-12-18）。だめなら枠を返して -1
static int open_folder(int fd, const char *path, int flags)
{
    if ((flags & O_ACCMODE) != O_RDONLY || (flags & (O_CREAT | O_TRUNC)))
        errno = EISDIR;
    else if (!vfs_make_key(path, vfs_files[fd].key))
        errno = ENAMETOOLONG;
    else {
        vfs_files[fd].dir = true;
        return fd;
    }
    slot_free(fd);
    return -1;
}

// 開いた fil の中身をキャッシュに入れ、枠 fd をキャッシュから読む形にする。入れられなければ false（fil のまま使う）
static bool move_to_cache(int fd, const char *key, FIL *fil)
{
    FC_LOCK();
    fc_misses++;
    FC_UNLOCK();
    struct fcache *c = fc_load(key, fil);   // 入れたら、この fd の分を数えてある
    if (!c)
        return false;
    f_close(fil);
    FC_LOCK();
    vfs_files[fd].fc = c;
    vfs_files[fd].pos = 0;
    FC_UNLOCK();
    return true;
}

static int open_file_unlocked(const char *path, int flags)
{
    // 読み出し専用ならキャッシュから。書き込むなら、そのパスのキャッシュを捨てる
    char key[FCACHE_PATH];
    bool cacheable = open_cacheable(path, flags, key);
    if (!cacheable && (flags & O_ACCMODE) != O_RDONLY)
        fc_invalidate(path);
    if (flags & O_CREAT)
        neg_forget(path, false);
    bool writing = cacheable && vfs_sync_writers(key);
    FC_LOCK();
    // vfs_lock を待つ間に、ほかのコアがキャッシュに入れたかもしれない（同じものを 2 つ入れないように）
    int fd = cacheable ? open_cached_locked(key) : -2;
    if (fd != -2) {
        FC_UNLOCK();
        return fd;
    }
    fd = slot_alloc_locked();
    FC_UNLOCK();
    if (fd < 0) {
        errno = EMFILE;
        return -1;
    }
    FIL *fil = &vfs_files[fd].fil;
    BYTE mode = open_mode(flags);
    FRESULT r = diskio_open_file(fil, path, mode);
    if (r != FR_OK) {
        // FatFs はフォルダを開こうとしても FR_NO_FILE（/ と . などは FR_INVALID_NAME）を返す。フォルダなら「ないパス」
        // として覚えない（覚えると、続く stat がフォルダを「ない」と答えた。2026-11-19、run がフォルダのアプリを開け
        // なかった）
        if ((r == FR_NO_FILE || r == FR_INVALID_NAME) && is_folder(path))
            return open_folder(fd, path, flags);
        if (cacheable && (r == FR_NO_FILE || r == FR_NO_PATH))
            neg_add(key);
        slot_free(fd);
        return vfs_set_errno_create(r);
    }
    if (cacheable && !writing && move_to_cache(fd, key, fil))
        return fd;
    if ((flags & O_TRUNC) && !(flags & O_CREAT) && (mode & FA_WRITE))
        r = f_truncate(fil);
    if (r == FR_OK && (flags & O_APPEND))
        r = f_lseek(fil, f_size(fil));
    if (r != FR_OK) {
        f_close(fil);
        slot_free(fd);
        return vfs_set_errno(r);
    }
    return fd;
}

int open_unlocked(const char *path, int flags)
{
    int fd = open_file_unlocked(path, flags);
    if (fd >= 0) {
        char key[FCACHE_PATH];
        bool ok = vfs_make_key(path, key);
        vfs_files[fd].ino = ok ? ino_of(key) : 0;
        strcpy(vfs_files[fd].key, ok ? key : "");
        vfs_files[fd].append = (flags & O_APPEND) != 0;
    }
    return fd;
}

// キャッシュから開いた fd を閉じる（vfs_fc_lock の中で）。キャッシュのものでなければ false
bool close_cached_locked(int fd)
{
    struct vfs_file *f = &vfs_files[fd];
    if (f->used && (f->null || f->tty || f->dir)) {   // /dev/null・/dev/tty・フォルダ: 枠を返すだけ
        f->null = 0;
        f->tty = f->dir = false;
        f->used = false;
        slot_gone_locked(fd);
        return true;
    }
    if (!f->used || !f->fc)
        return false;
    fc_release(f->fc);
    f->fc = nullptr;
    f->used = false;
    slot_gone_locked(fd);
    return true;
}

// vfs_lock の中で（FatFs で開いたもの）
int close_unlocked(int fd)
{
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    FC_LOCK();
    bool done = close_cached_locked(fd);
    FC_UNLOCK();
    if (done)
        return 0;
    bool wrote = (f->fil.flag & FA_WRITE) != 0;
    FRESULT r = f_close(&f->fil);
    if (wrote)
        mark_others_stale(fd);
    slot_free(fd);
    return r == FR_OK ? 0 : vfs_set_errno(r);
}
