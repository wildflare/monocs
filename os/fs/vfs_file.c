// FatFs のファイル: 開く・読む・書く・位置・切り詰め・書き出し（vfs_lock の中で呼ぶ *_unlocked）

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "../libc/console.h"
#include "../libc/socket_os.h"
#include "../libc/pipe_os.h"
#include "../kernel/lock.h"
#include "writeback.h"
#include "vfs_int.h"

static int open_file_unlocked(const char *path, int flags);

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

// 読み出し専用の fd か（キャッシュからか、FatFs の FA_READ だけ）
static bool read_only_fd(const struct vfs_file *f)
{
    return f->fc || !(f->fil.flag & FA_WRITE);
}

// 同じファイルを読み出し専用で開いているほかの fd があるか（vfs_lock の中で）
static bool others_reading(int fd)
{
    const struct vfs_file *w = &vfs_files[fd];
    if (!w->key[0])
        return false;
    for (int i = FD_CONSOLE_COUNT; i < VFS_MAX_FILES; i++) {
        const struct vfs_file *f = &vfs_files[i];
        if (i != fd && f->used && !f->null && !f->tty && f->ino == w->ino && read_only_fd(f) && !strcmp(f->key, w->key))
            return true;
    }
    return false;
}

// fd で書いたものを、同じファイルを読み出し専用で開いているほかの fd に見せる（vfs_lock の中で）
void mark_others_stale(int fd)
{
    const struct vfs_file *w = &vfs_files[fd];
    if (!w->key[0])
        return;
    // 書いている間に、ほかが読み出し専用で開いてキャッシュに入れたかもしれない（古い中身）。次の open が読み直すように
    fc_invalidate(w->key);
    FC_LOCK();
    for (int i = FD_CONSOLE_COUNT; i < VFS_MAX_FILES; i++) {
        struct vfs_file *f = &vfs_files[i];
        if (i != fd && f->used && !f->null && !f->tty && f->ino == w->ino && read_only_fd(f) && !strcmp(f->key, w->key))
            f->stale = true;
    }
    FC_UNLOCK();
}

// 書き込みで開いたままの fd が key にあれば、そこまで書いたもの（FatFs が fd に持つバッファと大きさ）を、これから開く・
// stat する人に見えるようにする（vfs_lock の中で）。Linux では write したものはすぐ見える。前は、閉じるか fsync するまで
// 大きさが変わらず、fflush の後に system("cat ファイル") が空だった（2026-12-24）。書いている fd があれば true:
// そのファイルはキャッシュに入れない（次の write で古くなるので。キャッシュになければ、stat・open は必ずここを通る）
bool vfs_sync_writers(const char *key)
{
    bool found = false;
    uint32_t ino = ino_of(key);
    for (int i = FD_CONSOLE_COUNT; i < VFS_MAX_FILES; i++) {
        struct vfs_file *f = &vfs_files[i];
        // fil.obj.fs: FatFs で開いている（閉じると 0。枠を取ったばかりの fd に、前の人の flag が残っていることがある）
        if (f->used && f->ino == ino && !f->null && !f->tty && !f->dir && f->fil.obj.fs && !read_only_fd(f) &&
            !strcmp(f->key, key)) {
            f_sync(&f->fil);        // 書いていなければ何もしない
            found = true;
        }
    }
    return found;
}

// stale の fd を開き直す（vfs_lock の中で）。開き直せなければ前のまま
static void refresh_unlocked(int fd)
{
    struct vfs_file *f = &vfs_files[fd];
    if (!f->used || !f->stale)
        return;
    f->stale = false;
    FSIZE_t pos = f->fc ? f->pos : f->past ? f->past_pos : f_tell(&f->fil);
    FIL fil;
    if (f_open(&fil, f->key, FA_READ | FA_OPEN_EXISTING) != FR_OK)
        return;
    struct fcache *old = f->fc;
    if (!old)
        f_close(&f->fil);
    // 書き込みで開いたときにキャッシュは捨ててあるので、新しい中身で入れ直す（入らなければ FatFs のまま）
    struct fcache *c = vfs_sync_writers(f->key) ? nullptr : fc_load(f->key, &fil);
    FC_LOCK();
    if (old)
        fc_release(old);
    f->past = false;
    if (c) {
        f->fc = c;
        f->pos = (uint32_t)pos;
    } else {
        f->fc = nullptr;
        f->fil = fil;
    }
    FC_UNLOCK();
    if (c) {
        f_close(&fil);
    } else if (pos > f_size(&f->fil)) {
        f->past = true;
        f->past_pos = (uint32_t)pos;
    } else {
        f_lseek(&f->fil, pos);
    }
}

void vfs_refresh(int fd)
{
    if (fd < FD_CONSOLE_COUNT || fd >= VFS_MAX_FILES || !vfs_files[fd].stale)
        return;
    klock_acquire(&vfs_lock);
    refresh_unlocked(fd);
    vfs_unlock();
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
        neg_forget(path);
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
        return vfs_set_errno(r);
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

// キャッシュから開いた fd を閉じる（vfs_fc_lock の中で）。キャッシュのものでなければ false
bool close_cached_locked(int fd)
{
    struct vfs_file *f = &vfs_files[fd];
    if (f->used && (f->null || f->tty || f->dir)) {   // /dev/null・/dev/tty・フォルダ: 枠を返すだけ
        f->null = f->tty = f->dir = false;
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

// キャッシュから開いた fd なら、そのキャッシュ（ロックを取らずに見る。上の vfs_fc_lock の説明）
struct fcache *cached_file(int fd)
{
    if (fd < FD_CONSOLE_COUNT || fd >= VFS_MAX_FILES || !vfs_files[fd].used)
        return nullptr;
    return vfs_files[fd].fc;
}

ssize_t read_unlocked(int fd, void *buf, size_t count)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT) {
        // コンソールは 1 文字ずつ返す（シェルのリダイレクトの間はファイルから。os/libc/syscalls.c）
        return console_read(fd, buf, count);
    }
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    if (f->fc) {
        size_t left = f->pos < f->fc->size ? f->fc->size - f->pos : 0;
        size_t n = count < left ? count : left;
        memcpy(buf, f->fc->data + f->pos, n);
        f->pos += n;
        return n;
    }
    if (f->past) {
        if (f->past_pos >= f_size(&f->fil))
            return 0;   // 終わりより先: 読むものはない
        FRESULT r = f_lseek(&f->fil, f->past_pos);  // ほかの fd で書き足されていた
        if (r != FR_OK)
            return vfs_set_errno(r);
        f->past = false;
    }
    UINT n;
    FRESULT r = f_read(&f->fil, buf, count, &n);
    return r == FR_OK ? (ssize_t)n : vfs_set_errno(r);
}

// 今の大きさから end まで 0 を書く（位置は end になる）。FR_DENIED はいっぱい
static FRESULT zero_fill(FIL *fil, FSIZE_t end)
{
    static const char zeros[512];
    FSIZE_t size = f_size(fil);
    FRESULT r = f_lseek(fil, size);
    while (r == FR_OK && size < end) {
        UINT n = (UINT)(end - size < sizeof zeros ? end - size : sizeof zeros), w;
        r = f_write(fil, zeros, n, &w);
        if (r == FR_OK && w < n)
            r = FR_DENIED;
        size += w;
    }
    return r;
}

ssize_t write_unlocked(int fd, const void *buf, size_t count)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT) {
        return console_write(fd, buf, count);  // stdout はリダイレクトの間はファイルへ（os/libc/syscalls.c）
    }
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    if (f->fc) {
        errno = EBADF;  // 読み出し専用で開いた
        return -1;
    }
    if (f->append) {
        f->past = false;
        FRESULT r = f_lseek(&f->fil, f_size(&f->fil));
        if (r != FR_OK)
            return vfs_set_errno(r);
    }
    if (f->past) {
        FRESULT r = f->past_pos > f_size(&f->fil) ? zero_fill(&f->fil, f->past_pos) : f_lseek(&f->fil, f->past_pos);
        if (r == FR_DENIED) {
            errno = ENOSPC;
            return -1;
        }
        if (r != FR_OK)
            return vfs_set_errno(r);
        f->past = false;
    }
    UINT n;
    FRESULT r = f_write(&f->fil, buf, count, &n);
    if (r != FR_OK)
        return vfs_set_errno(r);
    if (n < count && n == 0) {
        errno = ENOSPC;
        return -1;
    }
    // 同じファイルをほかの fd で読んでいれば、書いたものをすぐ見せる（Linux と同じ）。FatFs は書いたものを fd の
    // バッファと、閉じるまで書き換えない大きさに持つので、f_sync してから読む側を開き直させる。読む fd がなければ何もしない
    if (others_reading(fd) && f_sync(&f->fil) == FR_OK)
        mark_others_stale(fd);
    return n;
}

off_t lseek_unlocked(int fd, off_t offset, int whence)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT) {
        errno = ESPIPE;
        return -1;
    }
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;

    off_t base;
    switch (whence) {
    case SEEK_SET:  base = 0; break;
    case SEEK_CUR:  base = f->fc ? f->pos : f->past ? f->past_pos : f_tell(&f->fil); break;
    case SEEK_END:  base = f->fc ? f->fc->size : f_size(&f->fil); break;
    default:        errno = EINVAL; return -1;
    }
    off_t pos = base + offset;
    if (pos < 0 || pos > 0xFFFFFFFF) {
        errno = EINVAL;
        return -1;
    }
    if (f->fc) {
        f->pos = pos;
        return pos;
    }
    if ((FSIZE_t)pos > f_size(&f->fil)) {
        f->past = true;     // 大きさは変えない（write のときに 0 を書き足す）
        f->past_pos = (uint32_t)pos;
        return pos;
    }
    f->past = false;
    FRESULT r = f_lseek(&f->fil, pos);
    return r == FR_OK ? (off_t)f_tell(&f->fil) : vfs_set_errno(r);
}

// ftruncate: 大きさを length にする（短くするのは f_truncate、長くするのは 0 を書き足す（POSIX と同じく、増えた
// ところは 0）。読み書きの位置は変えない）。2026-11-20、SQLite
static int ftruncate_unlocked(int fd, off_t length)
{
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    if (f->fc || !(f->fil.flag & FA_WRITE)) {
        errno = EINVAL;     // 書き込みで開いていない
        return -1;
    }
    if (length < 0 || length > 0xFFFFFFFF) {
        errno = EINVAL;
        return -1;
    }
    FSIZE_t pos = f->past ? f->past_pos : f_tell(&f->fil), size = f_size(&f->fil);
    FRESULT r = FR_OK;
    if ((FSIZE_t)length < size) {
        r = f_lseek(&f->fil, (FSIZE_t)length);
        if (r == FR_OK)
            r = f_truncate(&f->fil);
    } else if ((FSIZE_t)length > size) {
        r = zero_fill(&f->fil, (FSIZE_t)length);
    }
    // 読み書きの位置は元のまま（新しい大きさより先なら、覚えておく）
    if (pos > f_size(&f->fil)) {
        f->past = true;
        f->past_pos = (uint32_t)pos;
    } else {
        f->past = false;
        FRESULT r2 = f_lseek(&f->fil, pos);
        if (r == FR_OK)
            r = r2;
    }
    if (r == FR_OK)
        r = f_sync(&f->fil);    // 大きさをディレクトリに書き、ほかの fd に見せる
    if (r == FR_OK)
        mark_others_stale(fd);
    if (r == FR_DENIED) {
        errno = ENOSPC;
        return -1;
    }
    return r == FR_OK ? 0 : vfs_set_errno(r);
}

int ftruncate(int fd, off_t length)
{
    fd = vfs_fd_slot(fd);
    if (socket_is_fd(fd) || pipe_is_fd(fd) || null_fd(fd) || dir_fd(fd) || (fd >= 0 && fd < FD_CONSOLE_COUNT)) {
        errno = dir_fd(fd) ? EISDIR : EINVAL;
        return -1;
    }
    klock_acquire(&vfs_lock);
    int r = ftruncate_unlocked(fd, length);
    vfs_unlock();
    return r;
}

int truncate(const char *path, off_t length)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0)
        return -1;
    int r = ftruncate(fd, length);
    int e = errno;
    close(fd);
    errno = e;
    return r;
}

// fsync・fdatasync: ファイルを書き出し（f_sync）、SD カードの書き込みのまとめ（os/fs/diskio.c）も書き出す
// （Linux と同じく、戻ったら SD カードに書かれている）。ふだんの書き込みは 1 秒以内にまとめて書き出す
int fsync_unlocked(int fd)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT)
        return 0;
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    FRESULT r = FR_OK;
    bool fil = !f->fc && !f->null && !f->dir;  // フォルダは書き出しだけ（項目の変更も一緒に SD カードへ）
    if (fil && (f->fil.flag & FA_WRITE))
        r = f_sync(&f->fil);
    if (r != FR_OK)
        return vfs_set_errno(r);
    if (fil && (f->fil.flag & FA_WRITE))
        mark_others_stale(fd);
    diskio_writeback(true);
    return 0;
}
