// SD カードへの書き出し（fsync・sync）、fsck.fat -a のための独り占め、SD カードを直接読み書きする口

#include <errno.h>
#include <unistd.h>
#include "sd.h"
#include "../kernel/lock.h"
#include "../libc/socket_os.h"
#include "writeback.h"
#include "vfs_int.h"

// 期限の来た書き込みのまとめを書き出す（force ならすべて。シェルが待つ間など）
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

// サービスのコアが回るたびに呼ぶ（os/kernel/svc_run.c）: 期限の来た書き込みを書き出しに回し、少しずつ書く。
// 書いている途中なら true（眠らずにまた呼ぶ）。カードもロックも待たない
bool vfs_writeback_poll(void)
{
    if (!diskio_pending()) {
        if (!diskio_due() || !klock_try(&vfs_lock))
            return false;
        diskio_writeback(false);
        klock_release(&vfs_lock);
    }
    diskio_step();
    return diskio_pending();
}

// fsync・fdatasync: ファイルを書き出し（f_sync）、SD カードの書き込みのまとめ（os/fs/diskio.c）も書き出す
// （Linux と同じく、戻ったら SD カードに書かれている）。ふだんの書き込みは 1 秒以内にまとめて書き出す
static int fsync_unlocked(int fd)
{
    if (fd >= 0 && fd < FD_CONSOLE_COUNT)
        return 0;
    struct vfs_file *f = vfs_get_file(fd);
    if (!f)
        return -1;
    if (vfs_is_writer(f)) {     // ほか（読み出し専用・フォルダ）は SD カードへの書き出しだけ
        FRESULT r = f_sync(&f->fil);
        if (r != FR_OK)
            return vfs_set_errno(r);
        mark_others_stale(fd);
    }
    if (!diskio_writeback(true)) {
        errno = EIO;
        return -1;
    }
    return 0;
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

// 書き込みで開いているすべてのファイルを書き出し（f_sync）、SD カードの書き込みのまとめも書き出す（vfs_lock の中で）
static void sync_all_locked(void)
{
    for (int fd = FD_CONSOLE_COUNT; fd < VFS_MAX_FILES; fd++)
        if (vfs_is_writer(&vfs_files[fd]) && f_sync(&vfs_files[fd].fil) == FR_OK)
            mark_others_stale(fd);
    diskio_writeback(true);
}

// sync（POSIX・Linux と同じ。2026-12-04 まではなかった）。シェルの sync も同じ
void sync(void)
{
    klock_acquire(&vfs_lock);
    sync_all_locked();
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
    sync_all_locked();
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
