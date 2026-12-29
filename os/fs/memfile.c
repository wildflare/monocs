// メモリの中の一時ファイル /dev/tmp/名前（2026-12-29）
//
// シェルのパイプ・$(...)・ヒアドキュメントと popen の一時ファイルに使う。前は SD カードの /tmp に置いていて、書くたびに
// VFS のロックを通るので、前に書かれたほかのファイルの書き出し（最初の書き込みから 1 秒後。vfs_unlock）の番に当たると、
// パイプに書いただけのプログラムがカードの書き終わりを待った（0.1〜0.2 秒。短いプログラムが何倍も遅く見えた）。
// ここのファイルは vfs_lock も書き出しも通らない。
//
// - 作ったアプリ・サービスが終わると消える（名前だけ。開いている fd があれば、中身は閉じるまで残る）。電源を切っても消える
// - フォルダは作れない。ls には出ない。名前は大文字と小文字を区別する
// - MEM_MAX（かメモリが足りなくなった所）より先は、SD カードの /tmp/.memN に置く。大きなデータのパイプも動くように
//
// ロックの順: mem_lock → vfs_lock・vfs_fc_lock。vfs_lock を持って、ここの関数を呼ばない

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../kernel/clock.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "../libc/heap.h"
#include "writeback.h"
#include "vfs_int.h"

#define PREFIX      "/dev/tmp/"
#define BLOCK       65536u
#define MEM_MAX     (16u << 20)
#define NBLOCKS     (MEM_MAX / BLOCK)

struct memfile {
    struct memfile *next;       // 名前のあるもののリスト
    char name[56];
    int owner;                  // 作ったもの（svc_owner）
    int refs;                   // 開いている fd と、リストの分
    uint32_t size, limit;       // limit より先は SD カードに
    time_t mtime;
    char *block[NBLOCKS];       // 前から順に、詰めて持つ
    FIL *spill;
    char spill_path[24];
};

static struct memfile *files;
static struct klock mem_lock = KLOCK_INIT;

bool memfile_path(const char *path)
{
    if (strncmp(path, PREFIX, sizeof PREFIX - 1))
        return false;
    size_t n = strlen(path + sizeof PREFIX - 1);
    return n > 0 && n < sizeof((struct memfile *)0)->name && !strchr(path + sizeof PREFIX - 1, '/');
}

struct memfile *memfile_of(int fd)
{
    return fd >= FD_CONSOLE_COUNT && fd < VFS_MAX_FILES && vfs_files[fd].used ? vfs_files[fd].mem : nullptr;
}

static struct memfile **find(const char *path)
{
    struct memfile **pp = &files;
    while (*pp && strcmp((*pp)->name, path + sizeof PREFIX - 1))
        pp = &(*pp)->next;
    return pp;
}

static void drop_spill(struct memfile *m)
{
    if (!m->spill)
        return;
    klock_acquire(&vfs_lock);
    f_close(m->spill);
    f_unlink(m->spill_path);
    vfs_unlock();
    free(m->spill);
    m->spill = nullptr;
}

static void release(struct memfile *m)
{
    if (--m->refs > 0)
        return;
    drop_spill(m);
    for (unsigned i = 0; i < NBLOCKS && m->block[i]; i++)
        free(m->block[i]);
    free(m);
}

static bool open_spill(struct memfile *m)
{
    static unsigned seq;
    m->spill = malloc(sizeof *m->spill);
    if (!m->spill)
        return false;
    snprintf(m->spill_path, sizeof m->spill_path, "/tmp/.mem%u", ++seq);
    klock_acquire(&vfs_lock);
    neg_forget(m->spill_path, false);
    FRESULT r = diskio_open_file(m->spill, m->spill_path, FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    vfs_unlock();
    if (r == FR_OK)
        return true;
    free(m->spill);
    m->spill = nullptr;
    return false;
}

// SD カードに逃がした分（pos は limit からの位置）。読み書きした量、-1 は errno
static ssize_t spill_io(struct memfile *m, uint32_t pos, void *buf, uint32_t n, bool writing)
{
    if (!m->spill && !open_spill(m)) {
        errno = ENOSPC;
        return -1;
    }
    UINT done = 0;
    klock_acquire(&vfs_lock);
    FRESULT r = f_lseek(m->spill, pos);
    if (r == FR_OK)
        r = writing ? f_write(m->spill, buf, n, &done) : f_read(m->spill, buf, n, &done);
    vfs_unlock();
    if (r != FR_OK)
        return vfs_set_errno(r);
    if (writing && !done) {
        errno = ENOSPC;
        return -1;
    }
    return done;
}

// pos から続けて書く（pos <= size。buf が NULL なら 0）。書けた量、1 バイトも書けなければ -1
static ssize_t put(struct memfile *m, uint32_t pos, const char *buf, size_t count)
{
    static const char zeros[512];
    size_t done = 0;
    while (done < count) {
        size_t n = count - done;
        const char *src = buf ? buf + done : zeros;
        if (!buf && n > sizeof zeros)
            n = sizeof zeros;
        if (pos < m->limit) {
            uint32_t i = pos / BLOCK, at = pos % BLOCK;
            if (!m->block[i] && !(m->block[i] = malloc(BLOCK))) {
                m->limit = i * BLOCK;       // メモリが足りない: ここから先は SD カードに
                continue;
            }
            if (n > BLOCK - at)
                n = BLOCK - at;
            memcpy(m->block[i] + at, src, n);
        } else {
            ssize_t w = spill_io(m, pos - m->limit, (void *)src, (uint32_t)n, true);
            if (w < 0)
                break;
            n = (size_t)w;
        }
        pos += n;
        done += n;
        if (pos > m->size)
            m->size = pos;
    }
    return done || !count ? (ssize_t)done : -1;
}

static ssize_t get(struct memfile *m, uint32_t pos, char *buf, size_t count)
{
    size_t done = 0;
    while (done < count && pos < m->size) {
        size_t n = count - done;
        if (n > m->size - pos)
            n = m->size - pos;
        if (pos < m->limit) {
            uint32_t at = pos % BLOCK;
            if (n > BLOCK - at)
                n = BLOCK - at;
            memcpy(buf + done, m->block[pos / BLOCK] + at, n);
        } else {
            ssize_t r = spill_io(m, pos - m->limit, buf + done, (uint32_t)n, false);
            if (r <= 0)
                return done ? (ssize_t)done : r;
            n = (size_t)r;
        }
        pos += n;
        done += n;
    }
    return (ssize_t)done;
}

// 大きさを length に。ロックの中で
static int resize(struct memfile *m, uint32_t length)
{
    if (length > m->size) {
        uint32_t add = length - m->size;
        return put(m, m->size, nullptr, add) == (ssize_t)add ? 0 : (errno = ENOSPC, -1);
    }
    if (length <= m->limit) {
        drop_spill(m);
        for (uint32_t i = (length + BLOCK - 1) / BLOCK; i < NBLOCKS && m->block[i]; i++) {
            free(m->block[i]);
            m->block[i] = nullptr;
        }
        m->limit = MEM_MAX;
    }
    m->size = length;       // 逃がした分の途中で切ったときは、大きさだけ（後ろは次の書き込みが上書きする）
    return 0;
}

// カーネル用のヒープで（アプリの終わりにアプリのヒープごと捨てられないように）、ロックを取って
static void begin(void)
{
    klock_acquire(&mem_lock);
    malloc_kernel_begin();
}

static void end(void)
{
    malloc_kernel_end();
    klock_release(&mem_lock);
}

static struct memfile *create(const char *path)
{
    struct memfile *m = calloc(1, sizeof *m);
    if (!m) {
        errno = ENOMEM;
        return nullptr;
    }
    strcpy(m->name, path + sizeof PREFIX - 1);
    m->owner = svc_owner();
    m->refs = 1;
    m->limit = MEM_MAX;
    m->mtime = (time_t)(clock_realtime_us() / 1000000);
    m->next = files;
    files = m;
    return m;
}

int memfile_open(const char *path, int flags)
{
    begin();
    struct memfile *m = *find(path);
    int fd = -1;
    if (m && (flags & O_CREAT) && (flags & O_EXCL)) {
        errno = EEXIST;
    } else if (!m && !(flags & O_CREAT)) {
        errno = ENOENT;
    } else if (m || (m = create(path))) {
        FC_LOCK();
        fd = slot_alloc_locked();
        if (fd >= 0) {
            struct vfs_file *f = &vfs_files[fd];
            f->mem = m;
            f->null = DEV_MEM;      // ほかの所からは、FIL を使わないものに見える
            f->append = (flags & O_APPEND) != 0;
            f->mem_mode = (flags & O_ACCMODE) == O_RDONLY ? FA_READ : (flags & O_ACCMODE) == O_WRONLY ? FA_WRITE : FA_READ | FA_WRITE;
        }
        FC_UNLOCK();
        if (fd < 0) {
            errno = EMFILE;
        } else {
            m->refs++;
            if ((flags & O_TRUNC) && (vfs_files[fd].mem_mode & FA_WRITE))
                resize(m, 0);
        }
    }
    end();
    return fd;
}

int memfile_close(int fd)
{
    begin();
    struct memfile *m = vfs_files[fd].mem;
    slot_free(fd);
    release(m);
    end();
    return 0;
}

// at が負なら fd の位置で（進める）。pread・pwrite は at から
ssize_t memfile_read(int fd, void *buf, size_t count, off_t at)
{
    struct vfs_file *f = &vfs_files[fd];
    if (!(f->mem_mode & FA_READ)) {
        errno = EBADF;
        return -1;
    }
    begin();
    ssize_t r = at > 0xFFFFFFFF ? 0 : get(f->mem, at < 0 ? f->pos : (uint32_t)at, buf, count);
    if (at < 0 && r > 0)
        f->pos += r;
    end();
    return r;
}

ssize_t memfile_write(int fd, const void *buf, size_t count, off_t at)
{
    struct vfs_file *f = &vfs_files[fd];
    if (!(f->mem_mode & FA_WRITE)) {
        errno = EBADF;
        return -1;
    }
    begin();
    struct memfile *m = f->mem;
    uint64_t pos = f->append ? m->size : at < 0 ? f->pos : (uint64_t)at;
    ssize_t r = -1;
    if (pos + count > 0xFFFFFFFF)
        errno = EFBIG;
    else if (!count)
        r = 0;
    else if (pos <= m->size || resize(m, (uint32_t)pos) == 0)      // 終わりより先: 間は 0
        r = put(m, (uint32_t)pos, buf, count);
    if (r > 0) {
        m->mtime = (time_t)(clock_realtime_us() / 1000000);
        if (at < 0)
            f->pos = (uint32_t)pos + r;
    }
    end();
    return r;
}

off_t memfile_lseek(int fd, off_t offset, int whence)
{
    struct vfs_file *f = &vfs_files[fd];
    off_t pos = offset + (whence == SEEK_CUR ? f->pos : whence == SEEK_END ? f->mem->size : 0);
    if ((whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) || pos < 0 || pos > 0xFFFFFFFF) {
        errno = EINVAL;
        return -1;
    }
    f->pos = (uint32_t)pos;
    return pos;
}

int memfile_ftruncate(int fd, off_t length)
{
    if (!(vfs_files[fd].mem_mode & FA_WRITE) || length < 0 || length > 0xFFFFFFFF) {
        errno = EINVAL;
        return -1;
    }
    begin();
    int r = resize(vfs_files[fd].mem, (uint32_t)length);
    end();
    return r;
}

static void fill(const struct memfile *m, struct stat *st)
{
    memset(st, 0, sizeof *st);
    st->st_dev = 2;
    st->st_ino = (ino_t)((uintptr_t)m >> 4);
    st->st_mode = S_IFREG | 0600;
    st->st_nlink = 1;
    st->st_size = m->size;
    st->st_blksize = 16384;     // picolibc の FILE のバッファの大きさ（vfs_path.c の VFS_BLKSIZE と同じ）
    st->st_blocks = (blkcnt_t)((m->size + 511ull) / 512);
    st->st_mtime = st->st_ctime = st->st_atime = m->mtime;
}

int memfile_fstat(int fd, struct stat *st)
{
    fill(vfs_files[fd].mem, st);
    return 0;
}

int memfile_stat(const char *path, struct stat *st)
{
    begin();
    struct memfile *m = *find(path);
    if (m)
        fill(m, st);
    end();
    if (m)
        return 0;
    errno = ENOENT;
    return -1;
}

int memfile_unlink(const char *path)
{
    begin();
    struct memfile **pp = find(path), *m = *pp;
    if (m) {
        *pp = m->next;
        release(m);
    }
    end();
    if (m)
        return 0;
    errno = ENOENT;
    return -1;
}

// アプリ・サービスの終わり: 開いたままの fd と、作ったファイルの名前を片付ける
void memfile_close_owner(int owner)
{
    for (int fd = FD_CONSOLE_COUNT; fd < VFS_MAX_FILES; fd++)
        if (memfile_of(fd) && vfs_files[fd].owner == owner)
            memfile_close(fd);
    begin();
    for (struct memfile **pp = &files; *pp;) {
        struct memfile *m = *pp;
        if (m->owner == owner) {
            *pp = m->next;
            release(m);
        } else {
            pp = &m->next;
        }
    }
    end();
}
