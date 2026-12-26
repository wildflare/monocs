// mmap・munmap・msync・mprotect・madvise（sys/mman.h。2026-11-20、SQLite の WAL の共有メモリ）
//
// Monocs はアドレス空間が 1 つで、アプリごとのページ表がない。mmap は、ページの境界にそろえたメモリを確保して返す:
//   - MAP_ANONYMOUS: 0 で埋めたメモリ
//   - ファイル: 確保したメモリにファイルの中身を読む（ファイルより先は 0）。MAP_SHARED で PROT_WRITE なら、msync・
//     munmap のときにファイルへ書き戻す（Linux のように書いたそばからファイルに見えるわけではない。同じところを
//     2 回 mmap すると別々のメモリになる）
//   - PROT_EXEC（自分で機械語を作るプログラム）: そこを含む 2MB の区切りを実行できるようにし、アプリの終わりに戻す
//     （mprotect でも。os/kernel/execmem.c）。付けなければ、Linux と同じく実行できない
// 確保はふつうの malloc なので、アプリが終わると（munmap しなくても）アプリ用のヒープごと消える。MAP_FIXED はない
#define _DEFAULT_SOURCE     // pread・pwrite の宣言
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "posix.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "../kernel/execmem.h"

#define MMAP_MAX  64
#define PAGE_SIZE 4096

typedef struct {
    void *addr;
    size_t len;
    int fd;             // ファイルなら fd、MAP_ANONYMOUS なら -1
    off_t off;
    bool writeback;     // MAP_SHARED で PROT_WRITE（msync・munmap で書き戻す）
    int owner;          // svc_owner()（ファイルと同じ持ち主。持ち主が終わったら mman_close_owner で外す）
} Map;

static Map maps[MMAP_MAX];
static struct klock mman_lock;

// off から n バイトを読む・書く（fd の位置は変えない）
static ssize_t rw_at(int fd, void *buf, size_t n, off_t off, bool write_it)
{
    size_t done = 0;
    while (done < n) {
        char *p = (char *)buf + done;
        ssize_t r = write_it ? pwrite(fd, p, n - done, off + (off_t)done) : pread(fd, p, n - done, off + (off_t)done);
        if (r < 0)
            return -1;
        if (r == 0)
            break;  // ファイルの終わり
        done += (size_t)r;
    }
    return (ssize_t)done;
}

static Map *find_map(void *addr)
{
    for (int i = 0; i < MMAP_MAX; i++)
        if (maps[i].addr && (char *)addr >= (char *)maps[i].addr &&
            (char *)addr < (char *)maps[i].addr + maps[i].len)
            return &maps[i];
    return nullptr;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
    (void)addr;     // 場所の希望は使わない
    bool anon = (flags & MAP_ANONYMOUS) != 0;
    if (len == 0 || (flags & MAP_FIXED) || !(flags & (MAP_SHARED | MAP_PRIVATE)) || (off & (PAGE_SIZE - 1)) ||
        (!anon && off < 0)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    size_t size = (len + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
    char *p = memalign(PAGE_SIZE, size);
    if (!p) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    memset(p, 0, size);
    if (!anon && rw_at(fd, p, len, off, false) < 0) {
        free(p);
        return MAP_FAILED;  // errno は read・lseek（EBADF など）
    }
    klock_acquire(&mman_lock);
    Map *m = nullptr;
    for (int i = 0; i < MMAP_MAX && !m; i++)
        if (!maps[i].addr)
            m = &maps[i];
    if (m)
        *m = (Map){.addr = p, .len = size, .fd = anon ? -1 : fd, .off = off,
                   .writeback = !anon && (flags & MAP_SHARED) && (prot & PROT_WRITE), .owner = svc_owner()};
    klock_release(&mman_lock);
    if (!m) {
        free(p);
        errno = ENOMEM;
        return MAP_FAILED;
    }
    if (prot & PROT_EXEC)
        exec_mark(p, size);
    return p;
}

// 書き戻す（msync・munmap。ファイルの大きさは変えない: 今の大きさより先は書かない）
static int write_back(const Map *m)
{
    if (!m->writeback)
        return 0;
    off_t end = lseek(m->fd, 0, SEEK_END);
    if (end < 0)
        return -1;
    if (end <= m->off)
        return 0;
    size_t n = (size_t)(end - m->off) < m->len ? (size_t)(end - m->off) : m->len;
    return rw_at(m->fd, m->addr, n, m->off, true) < 0 ? -1 : 0;
}

int munmap(void *addr, size_t len)
{
    (void)len;      // 一部だけ外すことはできない（mmap の全体を外す）
    klock_acquire(&mman_lock);
    Map *m = find_map(addr);
    Map copy = m ? *m : (Map){0};
    if (m)
        m->addr = nullptr;
    klock_release(&mman_lock);
    if (!m) {
        errno = EINVAL;
        return -1;
    }
    int r = write_back(&copy);
    free(copy.addr);
    return r;
}

int msync(void *addr, size_t len, int flags)
{
    (void)len;
    (void)flags;
    klock_acquire(&mman_lock);
    Map *m = find_map(addr);
    Map copy = m ? *m : (Map){0};
    klock_release(&mman_lock);
    if (!m) {
        errno = ENOMEM;
        return -1;
    }
    return write_back(&copy);
}

// 変えられるのは、実行できるようにする（PROT_EXEC）だけ。読み書きはいつもできる
int mprotect(void *addr, size_t len, int prot)
{
    if ((uintptr_t)addr & (PAGE_SIZE - 1)) {
        errno = EINVAL;
        return -1;
    }
    if ((prot & PROT_EXEC) && len && !exec_mark(addr, len)) {
        errno = ENOMEM;
        return -1;
    }
    return 0;
}

int madvise(void *addr, size_t len, int advice)
{
    (void)addr;
    (void)len;
    (void)advice;
    return 0;
}

int posix_madvise(void *addr, size_t len, int advice)
{
    (void)addr;
    (void)len;
    (void)advice;
    return 0;
}

// 持ち主（アプリ・サービス）が終わった（os/slimcc/run.c、os/kernel/svc.c）: その mmap を外して解放する（書き戻しは
// しない: Linux は終わるときにも書き戻すが、ここでは fd がもう閉じられている。msync・munmap を使う）
void mman_close_owner(int owner)
{
    for (;;) {
        void *p = nullptr;
        klock_acquire(&mman_lock);
        for (int i = 0; i < MMAP_MAX && !p; i++)
            if (maps[i].addr && maps[i].owner == owner) {
                p = maps[i].addr;
                maps[i].addr = nullptr;
            }
        klock_release(&mman_lock);
        if (!p)
            return;
        free(p);
    }
}

// mlock・mlockall（2026-12-03）: ページングがない（メモリはいつも RAM にある）ので、何もしない。Linux の
// リアルタイムのプログラム（cyclictest など）が呼ぶ
int mlock(const void *addr, size_t len)
{
    (void)addr;
    (void)len;
    return 0;
}

int munlock(const void *addr, size_t len)
{
    (void)addr;
    (void)len;
    return 0;
}

int mlockall(int flags)
{
    (void)flags;
    return 0;
}

int munlockall(void)
{
    return 0;
}
