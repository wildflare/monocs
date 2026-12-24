// ファイルの操作の入口（POSIX の open・read・write など）と、VFS のロック・始まり・SD カードを直接読み書きする口
// 中身は vfs_file.c（FatFs のファイル）・vfs_path.c（パスの操作）・vfs_fd.c（番号と dup）・fcache.c（キャッシュ）

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../libc/console.h"
#include "../libc/termios_os.h"
#include "../libc/socket_os.h"
#include "../libc/pipe_os.h"
#include "../kernel/lock.h"
#include "writeback.h"
#include "sd.h"
#include "../kernel/svc.h"
#include "vfs_int.h"

// ファイルの表と FatFs（作業用の領域、カレントディレクトリなど）を守るロック。
// 公開する関数は、このロックを取ってから *_unlocked を呼ぶ（ファイルの末尾）。
// FatFs の FF_FS_REENTRANT は使わない（FatFs を呼ぶのは VFS だけで、ファイルの表も同じロックで守るため）
struct klock vfs_lock = KLOCK_INIT;

// vfs_lock を外す。1 つの操作を終えたところなので、期限の来た SD カードへの書き出しをここでする（2026-12-04。
// 前は FatFs の読み書き・CTRL_SYNC のついでにしていて、rename で行き先を消した直後など、操作の途中の形を
// 書き出すことがあった）
void vfs_unlock(void)
{
    diskio_writeback(false);
    klock_release(&vfs_lock);
}

FATFS vfs_fatfs;
bool vfs_mounted;

// FRESULT を errno に変換する
static int fresult_to_errno(FRESULT r)
{
    switch (r) {
    case FR_OK:                 return 0;
    case FR_NO_FILE:
    case FR_NO_PATH:            return ENOENT;
    case FR_INVALID_NAME:       return EINVAL;
    case FR_DENIED:             return EACCES;
    case FR_EXIST:              return EEXIST;
    case FR_WRITE_PROTECTED:    return EROFS;
    case FR_NOT_READY:
    case FR_NOT_ENABLED:
    case FR_NO_FILESYSTEM:      return ENODEV;
    case FR_TOO_MANY_OPEN_FILES: return EMFILE;
    case FR_NOT_ENOUGH_CORE:    return ENOMEM;
    case FR_INVALID_PARAMETER:  return EINVAL;
    case FR_LOCKED:             return EBUSY;
    default:                    return EIO;
    }
}

int vfs_set_errno(FRESULT r)
{
    errno = fresult_to_errno(r);
    return -1;
}

static bool vfs_init_unlocked(void)
{
    FRESULT r = f_mount(&vfs_fatfs, "", 1);
    vfs_mounted = (r == FR_OK);
    if (vfs_mounted)
        diskio_set_volume(&vfs_fatfs);
    return vfs_mounted;
}

static void vfs_close_owner_unlocked(int owner)
{
    for (int fd = FD_CONSOLE_COUNT; fd < VFS_MAX_FILES; fd++) {
        FC_LOCK();
        bool mine = vfs_files[fd].used && vfs_files[fd].owner == owner;
        bool fatfs_file = mine && !close_cached_locked(fd);
        FC_UNLOCK();
        if (fatfs_file) {
            f_close(&vfs_files[fd].fil);
            slot_free(fd);
        }
    }
    dirs_close_owner_unlocked(owner);
}

// ロックを取って呼ぶ（コア 1〜3 から呼ばれてもよいように）
void vfs_sync(bool force)
{
    unsigned dirty;
    uint64_t flushes, rewrites;
    diskio_writeback_info(&dirty, &flushes, &rewrites, nullptr);
    if (!dirty)
        return;     // ロックを取らずに調べる（シェルの待ちの間に何度も呼ばれるため）
    klock_acquire(&vfs_lock);
    diskio_writeback(force);
    vfs_unlock();
}

bool vfs_init(void)
{
    klock_acquire(&vfs_lock);
    bool r = vfs_init_unlocked();
    vfs_unlock();
    return r;
}

// ---- /dev/null（Linux と同じく、ファイルとして開ける: 書いたものを捨て、読むとすぐ終わり）。SD カードには
// 何もなく、ファイルの表の枠だけを使う。シェルのリダイレクト（> /dev/null。os/libc/syscalls.c）は別の仕組み ----
bool vfs_is_dev_null(const char *path)
{
    return !strcmp(path, "/dev/null");
}

bool null_fd(int fd)
{
    return fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES && vfs_files[fd].used && vfs_files[fd].null;
}

// /dev/tty（2026-12-15）: 端末そのもの。標準入力がパイプ・ファイルのときも、キーを端末から読む（Linux の less が
// ls | less でキーを読むのと同じ。curses を本物の ncurses に 1 本化したので要る）
bool is_dev_tty(const char *path)
{
    return !strcmp(path, "/dev/tty");
}

bool vfs_fd_is_tty(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES && vfs_files[fd].used && vfs_files[fd].tty;
}

// open で開いたフォルダの fd か（vfs_files[].dir）
bool dir_fd(int fd)
{
    return fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES && vfs_files[fd].used && vfs_files[fd].dir;
}

// open で開いたフォルダの fd のパス（fchdir と *at の土台。os/libc/dirent.c）。ほかの fd なら NULL
const char *vfs_fd_dir_path(int fd)
{
    fd = vfs_fd_slot(fd);
    return dir_fd(fd) ? vfs_files[fd].key : nullptr;
}

void null_stat(struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFCHR | 0666;
    st->st_nlink = 1;
    st->st_blksize = 4096;
}

// アプリの open（OS の関数の表。os/api/api.def）: アプリが 0〜2 を閉じていれば、いちばん小さいそれを返す（Linux と
// 同じく、空いているいちばん小さい番号。close(0); open("/dev/null", …) など）。中身は枠に置いたまま、枠の番号は
// 隠す（dup と同じ）。カーネルの中の open（シェルのリダイレクトなど）は、いつも枠の番号（3〜）
int app_open(const char *path, int flags, ...)
{
    bool remap = svc_owner() <= 0 && (vfs_fd_map[0] == FD_MAP_CLOSED || vfs_fd_map[1] == FD_MAP_CLOSED ||
                                      vfs_fd_map[2] == FD_MAP_CLOSED);
    vfs_alloc_high = remap;
    int s = open(path, flags, 0);
    vfs_alloc_high = false;
    if (s < FD_CONSOLE_COUNT || !remap)
        return s;
    FC_LOCK();
    int n = s;
    for (int c = 0; c < FD_CONSOLE_COUNT && n == s; c++)
        if (vfs_fd_map[c] == FD_MAP_CLOSED && slot_live_locked(s)) {
            point_locked(c, s, (flags & O_CLOEXEC) != 0);
            fd_hidden[s] = true;
            n = c;
        }
    FC_UNLOCK();
    return n;
}

// path を開いて 0〜2 の target に向ける（/usr/bin/sh のリダイレクト。monocs_fd_open）。中身の枠は表の上から取って
// 番号を隠す（open して dup2・close すると、その番号が動かすプログラムの open に使われず、Linux とずれた）
int vfs_open_console(int target, const char *path, int flags)
{
    if (target < 0 || target >= FD_CONSOLE_COUNT) {
        errno = EBADF;
        return -1;
    }
    vfs_alloc_high = true;
    int s = open(path, flags, 0644);
    vfs_alloc_high = false;
    if (s < 0)
        return -1;
    console_fd_changing(target);
    if (target != 1)
        console_fd_changing(1);
    FC_LOCK();
    int obj = -1;
    if (!slot_live_locked(s)) {
        FC_UNLOCK();
        errno = EBADF;
        return -1;
    }
    int m = vfs_fd_map[target];
    if (m > 0)
        obj = unref_locked(m - 1);
    point_locked(target, s, false);
    fd_hidden[s] = true;
    FC_UNLOCK();
    if (obj >= 0)
        vfs_close_object(obj);
    return target;
}

int open(const char *path, int flags, ...)
{
    if (vfs_is_dev_null(path) || is_dev_tty(path)) {
        FC_LOCK();
        int fd = slot_alloc_locked();
        if (fd >= 0) {
            vfs_files[fd].null = vfs_is_dev_null(path);
            vfs_files[fd].tty = !vfs_files[fd].null;
        }
        FC_UNLOCK();
        if (fd < 0)
            errno = EMFILE;
        return fd;
    }
    // キャッシュに当たれば vfs_lock を取らない
    char key[FCACHE_PATH];
    FC_LOCK();
    int r = open_cacheable(path, flags, key) ? open_cached_locked(key) : -2;
    FC_UNLOCK();
    if (r == -2) {
        klock_acquire(&vfs_lock);
        r = open_unlocked(path, flags);
        vfs_unlock();
    }
    // フォルダでないものに O_DIRECTORY は ENOTDIR（Linux と同じ。_FDIRECTORY は O_DIRECTORY: カーネルは ISO の C23
    // なので名前が隠れる）
    if (r >= 0 && (flags & _FDIRECTORY) && !dir_fd(r)) {
        close(r);
        errno = ENOTDIR;
        return -1;
    }
    return r;
}

// 枠 fd の中身を閉じる（どの番号も指していないとき）
int vfs_close_object(int fd)
{
    if (socket_is_fd(fd))
        return socket_close(fd);    // ソケット（os/libc/socket.c）
    if (pipe_is_fd(fd))
        return pipe_close(fd);      // pipe（os/libc/pipe.c）
    if (epoll_is_fd(fd))
        return epoll_fd_close(fd);  // epoll・timerfd（os/libc/epoll.c）
    if (fd < 0 || fd >= VFS_MAX_FILES) {
        errno = EBADF;
        return -1;
    }
    FC_LOCK();
    bool done = close_cached_locked(fd);
    FC_UNLOCK();
    if (done)
        return 0;
    klock_acquire(&vfs_lock);
    int r = close_unlocked(fd);
    vfs_unlock();
    return r;
}

int close(int fd)
{
    if (console_number(fd))
        console_fd_changing(fd);    // まとめていた出力を先に書く（os/libc/syscalls.c）
    int obj, forget;
    FC_LOCK();
    int r = unbind_locked(fd, &obj, &forget);
    FC_UNLOCK();
    if (forget >= 0 && obj != forget)
        epoll_forget(forget);       // 番号を閉じたら epoll から外す（中身を閉じるときは vfs_close_object が外す）
    if (obj >= 0)
        r = vfs_close_object(obj);
    return r;
}

ssize_t read(int fd, void *buf, size_t count)
{
    fd = vfs_fd_slot(fd);   // dup した番号は中身の枠に（0〜2 はコンソールの既定の向け先）
    if (fd >= 0 && fd < FD_CONSOLE_COUNT)
        return read_unlocked(fd, buf, count); // キー入力を待つ間もロックを持たない
    if (socket_is_fd(fd))
        return socket_read(fd, buf, count);
    if (pipe_is_fd(fd))
        return pipe_read(fd, buf, count);
    if (epoll_is_fd(fd))
        return epoll_fd_read(fd, buf, count);   // timerfd は満了の数、epoll は EINVAL
    if (null_fd(fd))
        return 0;
    if (dir_fd(fd)) {
        errno = EISDIR;
        return -1;
    }
    if (vfs_fd_is_tty(fd))
        return term_read(buf, (int)(count < 65536 ? count : 65536));
    vfs_refresh(fd);
    struct fcache *c = cached_file(fd);
    if (c) {
        // キャッシュから: ロックを取らない
        struct vfs_file *f = &vfs_files[fd];
        size_t left = f->pos < c->size ? c->size - f->pos : 0;
        size_t n = count < left ? count : left;
        memcpy(buf, c->data + f->pos, n);
        f->pos += n;
        return n;
    }
    klock_acquire(&vfs_lock);
    ssize_t r = read_unlocked(fd, buf, count);
    vfs_unlock();
    return r;
}

ssize_t write(int fd, const void *buf, size_t count)
{
    fd = vfs_fd_slot(fd);
    if (fd >= FD_CONSOLE_COUNT)
        console_flush_for(fd);  // dup2(fd, 1) で stdout がまとめていた分を先に
    if (fd >= 0 && fd < FD_CONSOLE_COUNT)
        return write_unlocked(fd, buf, count); // キー入力を待つ間もロックを持たない
    if (socket_is_fd(fd))
        return socket_write(fd, buf, count);
    if (pipe_is_fd(fd))
        return pipe_write(fd, buf, count);
    if (epoll_is_fd(fd)) {
        errno = EINVAL;
        return -1;
    }
    if (null_fd(fd))
        return (ssize_t)count;
    if (dir_fd(fd)) {
        errno = EBADF;      // 読み出し専用でしか開けない
        return -1;
    }
    if (vfs_fd_is_tty(fd))
        return tty_write(buf, count);
    klock_acquire(&vfs_lock);
    ssize_t r = write_unlocked(fd, buf, count);
    vfs_unlock();
    return r;
}

// pread・pwrite: fd の位置を変えずに、offset から読む・書く。キャッシュにあるファイルは写すだけ、ほかは VFS のロックを
// 持ったまま位置を動かして戻す（同じ fd をほかのスレッドが使っていても混ざらない）。誤りは Linux と同じ
static int check_at(int fd, off_t offset)
{
    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }
    if ((fd >= 0 && fd < FD_CONSOLE_COUNT) || socket_is_fd(fd) || pipe_is_fd(fd) || epoll_is_fd(fd) || vfs_fd_is_tty(fd)) {
        errno = ESPIPE;
        return -1;
    }
    return 0;
}

static ssize_t rw_at(int fd, void *buf, size_t count, off_t offset, bool writing)
{
    klock_acquire(&vfs_lock);
    ssize_t r = -1;
    off_t save = lseek_unlocked(fd, 0, SEEK_CUR);
    if (save >= 0 && lseek_unlocked(fd, offset, SEEK_SET) >= 0) {
        r = writing ? write_unlocked(fd, buf, count) : read_unlocked(fd, buf, count);
        int e = errno;
        lseek_unlocked(fd, save, SEEK_SET);
        errno = e;
    }
    vfs_unlock();
    return r;
}

ssize_t pread(int fd, void *buf, size_t count, off_t offset)
{
    fd = vfs_fd_slot(fd);
    if (check_at(fd, offset) != 0)
        return -1;
    if (null_fd(fd))
        return 0;
    if (dir_fd(fd)) {
        errno = EISDIR;
        return -1;
    }
    vfs_refresh(fd);
    struct fcache *c = cached_file(fd);
    if (!c)
        return rw_at(fd, buf, count, offset, false);
    size_t left = (size_t)offset < c->size ? c->size - (size_t)offset : 0;
    size_t n = count < left ? count : left;
    memcpy(buf, c->data + (n ? offset : 0), n);
    return (ssize_t)n;
}

ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset)
{
    fd = vfs_fd_slot(fd);
    if (check_at(fd, offset) != 0)
        return -1;
    if (null_fd(fd))
        return (ssize_t)count;
    if (dir_fd(fd)) {
        errno = EBADF;      // 読み出し専用でしか開けない
        return -1;
    }
    return rw_at(fd, (void *)buf, count, offset, true);
}

off_t lseek(int fd, off_t offset, int whence)
{
    fd = vfs_fd_slot(fd);
    if (null_fd(fd) || dir_fd(fd))
        return 0;
    if (socket_is_fd(fd) || pipe_is_fd(fd) || epoll_is_fd(fd) || vfs_fd_is_tty(fd)) {
        errno = ESPIPE;
        return -1;
    }
    vfs_refresh(fd);
    if (cached_file(fd))
        return lseek_unlocked(fd, offset, whence);  // キャッシュから: ロックを取らない（FatFs を使わない）
    klock_acquire(&vfs_lock);
    off_t r = lseek_unlocked(fd, offset, whence);
    vfs_unlock();
    return r;
}

int fstat(int fd, struct stat *st)
{
    fd = vfs_fd_slot(fd);
    if (socket_is_fd(fd)) {
        memset(st, 0, sizeof *st);
        st->st_mode = S_IFSOCK | 0777;
        return 0;
    }
    if (pipe_is_fd(fd)) {
        pipe_fstat(fd, st);
        return 0;
    }
    if (epoll_is_fd(fd)) {
        epoll_fstat(fd, st);
        return 0;
    }
    if (null_fd(fd) || vfs_fd_is_tty(fd)) {
        null_stat(st);
        return 0;
    }
    if (dir_fd(fd))
        return stat(vfs_files[fd].key, st);
    vfs_refresh(fd);
    if (cached_file(fd))
        return fstat_unlocked(fd, st);  // キャッシュから: ロックを取らない
    klock_acquire(&vfs_lock);
    int r = fstat_unlocked(fd, st);
    vfs_unlock();
    return r;
}

int fsync(int fd)
{
    fd = vfs_fd_slot(fd);
    if (socket_is_fd(fd)) {
        errno = EINVAL;
        return -1;
    }
    if (null_fd(fd))
        return 0;
    klock_acquire(&vfs_lock);
    int r = fsync_unlocked(fd);
    vfs_unlock();
    return r;
}

int fdatasync(int fd)
{
    return fsync(fd);
}

// sync: 書き込みで開いているすべてのファイルを書き出し（f_sync）、SD カードの書き込みのまとめも書き出す
// （POSIX・Linux と同じ。2026-12-04 まではなかった）。シェルの sync も同じ
void sync(void)
{
    klock_acquire(&vfs_lock);
    for (int fd = FD_CONSOLE_COUNT; fd < VFS_MAX_FILES; fd++) {
        struct vfs_file *f = &vfs_files[fd];
        if (f->used && !f->fc && !f->null && (f->fil.flag & FA_WRITE) && f_sync(&f->fil) == FR_OK)
            mark_others_stale(fd);
    }
    diskio_writeback(true);
    vfs_unlock();
}

// fsck.fat -a が FAT を直す間、ファイルシステムを独り占めする（2026-12-04）。書き込みで開いているファイルは
// f_sync して、FatFs が使い始めたクラスタをフォルダからたどれるようにし（でないと「どのファイルにも属さない」と
// 見えて空きに戻される）、遅らせている書き込みを書き出してから戻る。間は、このコアの monocs_disk_read・write だけ
// を使う（ロックは同じコアなら重ねて取れる）。vfs_repair_end で、FatFs が覚えている FAT の窓・空きの数と、
// 読み出しのキャッシュを捨ててから外す
void vfs_repair_begin(void)
{
    klock_acquire(&vfs_lock);
    for (int fd = FD_CONSOLE_COUNT; fd < VFS_MAX_FILES; fd++) {
        struct vfs_file *f = &vfs_files[fd];
        if (f->used && !f->fc && !f->null && (f->fil.flag & FA_WRITE) && f_sync(&f->fil) == FR_OK)
            mark_others_stale(fd);
    }
    diskio_writeback(true);
}

void vfs_repair_end(void)
{
    diskio_writeback(true);
    diskio_discard();
    vfs_fatfs.winsect = (LBA_t)0 - 1;   // 窓の中身を読み直させる（汚れていない: begin で書き出した）
    vfs_fatfs.wflag = 0;
    vfs_fatfs.free_clst = 0xFFFFFFFF;   // 空きの数は数え直させる
    klock_release(&vfs_lock);
}

// fd を、アプリ・サービスの終わりに閉じないものにする（シェルのリダイレクトのファイル。os/libc/syscalls.c）
void vfs_keep_open(int fd)
{
    FC_LOCK();
    struct vfs_file *f = vfs_get_file(fd);
    if (f)
        f->owner = VFS_OWNER_KERNEL;
    FC_UNLOCK();
}

void vfs_close_owner(int owner)
{
    held_release_owner(owner);
    // owner が dup した番号を外す（中身は、それぞれの持ち主の後始末で閉じる。残っていれば、ここで閉じる）
    for (int n = FD_CONSOLE_COUNT; n < VFS_MAX_FILES; n++) {
        if (!vfs_fd_map[n] || fd_owner[n] != owner)
            continue;
        FC_LOCK();
        int obj = -1;
        if (vfs_fd_map[n] && fd_owner[n] == owner) {
            obj = unref_locked(vfs_fd_map[n] - 1);
            vfs_fd_map[n] = 0;
            fd_cloexec[n] = false;
        }
        FC_UNLOCK();
        if (obj >= 0)
            vfs_close_object(obj);
    }
    klock_acquire(&vfs_lock);
    vfs_close_owner_unlocked(owner);
    vfs_unlock();
}

// SD カードを直接読み書きする（サービスの HTTP サーバーの区画の取り出し・書き戻し）。FatFs と同じロックの中で
static int vfs_raw(bool write, uint32_t sector, uint32_t count, void *buf)
{
    klock_acquire(&vfs_lock);
    bool ok = write ? sd_write(sector, count, buf) : sd_read(sector, count, buf);
    vfs_unlock();
    return ok ? 0 : -1;
}

int vfs_raw_read(uint32_t sector, uint32_t count, void *buf)
{
    return vfs_raw(false, sector, count, buf);
}

int vfs_raw_write(uint32_t sector, uint32_t count, const void *buf)
{
    return vfs_raw(true, sector, count, (void *)buf);
}

// SD カードを独り占めして fn を呼ぶ（まだ書いていない分を書き出してから。シェルの sdtest）
int vfs_exclusive(int (*fn)(void *), void *arg)
{
    klock_acquire(&vfs_lock);
    diskio_writeback(true);
    int r = fn(arg);
    vfs_unlock();
    return r;
}

void vfs_discard(void)
{
    klock_acquire(&vfs_lock);
    diskio_discard();
    vfs_unlock();
}
