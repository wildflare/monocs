// epoll（2026-12-04。Linux のサーバーのプログラムを、ソースのまま動かすため）。timerfd は timerfd.c。
//   - epoll: 見張る fd の一覧を持ち、epoll_wait は poll と同じ調べ方（os/libc/select.c の fd_poll_events）を繰り返す。
//     何も起きていなければ、次の割り込み・受信まで眠る（コア 1〜3 のスレッドでは cpu_wait の wfe）
//   - EPOLLET（エッジ）: 前に知らせた後に、新しく届いたもの（データ・接続・閉じた・満了。socket_events など）があるか、
//     その fd を読み書きしたか（epoll_note_io）、用意できていない状態を見たときだけ、もう一度知らせる
//   - EPOLLONESHOT: 知らせたら、EPOLL_CTL_MOD まで止める。EPOLLEXCLUSIVE・EPOLLWAKEUP は受け付けるだけ
//   - 閉じた fd は、すべての epoll から外す（Linux と同じ。vfs_fd_put_socket から epoll_forget）
//   - ふつうのファイルは EPERM（Linux と同じ）。ソケット・pipe・timerfd・ほかの epoll・端末（fd 0〜2）を見張れる
//   - fd はファイル・ソケットと同じ番号の並び（vfs_fd_take_socket）。アプリ・サービスの終わりに閉じる（epoll_close_owner）
#define _GNU_SOURCE
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../api/include/poll.h"
#include "epoll_int.h"
#include "signal_os.h"
#include "socket_os.h"
#include "pipe_os.h"
#include "heap.h"
#include "pthread_os.h"
#include "timeconv.h"
#include "../fs/vfs.h"
#include "../kernel/svc.h"
#include "cpu.h"

int fd_poll_events(int fd);     // os/libc/select.c

#define ITEMS_MAX   4096        // 1 つの epoll が見張る fd

static Obj objs[OBJ_MAX];
static int16_t obj_at[VFS_MAX_FILES];       // fd → objs の番号 + 1
static uint32_t io_gen[VFS_MAX_FILES];      // fd を読み書きした回数（EPOLLET）
struct klock epoll_lock = KLOCK_INIT;

// fd を読み書きした回数（dup した番号は中身の枠。os/fs/vfs.h）
static uint32_t io_count(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= 0 && fd < VFS_MAX_FILES ? io_gen[fd] : 0;
}

Obj *epoll_obj_locked(int fd)
{
    fd = vfs_fd_slot(fd);
    if (fd < 0 || fd >= VFS_MAX_FILES || !obj_at[fd])
        return nullptr;
    Obj *o = &objs[obj_at[fd] - 1];
    return o->kind ? o : nullptr;
}

bool epoll_is_fd(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= 0 && fd < VFS_MAX_FILES && obj_at[fd] && objs[obj_at[fd] - 1].kind;
}

void epoll_note_io(int fd)
{
    fd = vfs_fd_slot(fd);
    if (fd >= 0 && fd < VFS_MAX_FILES)
        io_gen[fd]++;
}

int epoll_make(int kind, bool nonblock)
{
    int fd = vfs_fd_take_socket();
    if (fd < 0)
        return epoll_fail(EMFILE);
    klock_acquire(&epoll_lock);
    for (int i = 0; i < OBJ_MAX; i++)
        if (!objs[i].kind) {
            objs[i] = (Obj){.kind = kind, .owner = svc_owner(), .fd = fd, .nonblock = nonblock};
            obj_at[fd] = (int16_t)(i + 1);
            io_gen[fd]++;
            klock_release(&epoll_lock);
            return fd;
        }
    klock_release(&epoll_lock);
    vfs_fd_put_socket(fd);
    return epoll_fail(ENFILE);
}

int epoll_fd_close(int fd)
{
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(fd);
    if (!o) {
        klock_release(&epoll_lock);
        return epoll_fail(EBADF);
    }
    Item *items = o->items;
    *o = (Obj){0};
    obj_at[fd] = 0;
    klock_release(&epoll_lock);
    free(items);
    vfs_fd_put_socket(fd);      // ほかの epoll からも外す（epoll_forget）
    cpu_wake_waiters();
    return 0;
}

void epoll_close_owner(int owner)
{
    for (int i = 0; i < OBJ_MAX; i++)
        if (objs[i].kind && objs[i].owner == owner)
            epoll_fd_close(objs[i].fd);
}

void epoll_forget(int fd)
{
    if (fd < 0 || fd >= VFS_MAX_FILES)
        return;
    klock_acquire(&epoll_lock);
    for (int i = 0; i < OBJ_MAX; i++) {
        Obj *o = &objs[i];
        if (o->kind != K_EPOLL)
            continue;
        for (int k = 0; k < o->n; k++)
            if (o->items[k].fd == fd) {
                o->items[k] = o->items[--o->n];
                break;
            }
    }
    klock_release(&epoll_lock);
}

int epoll_get_flags(int fd)
{
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(fd);
    int r = o ? O_RDWR | (o->nonblock ? O_NONBLOCK : 0) : epoll_fail(EBADF);
    klock_release(&epoll_lock);
    return r;
}

int epoll_set_flags(int fd, int flags)
{
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(fd);
    if (o)
        o->nonblock = (flags & O_NONBLOCK) != 0;
    klock_release(&epoll_lock);
    return o ? 0 : epoll_fail(EBADF);
}

void epoll_fstat(int fd, struct stat *st)
{
    (void)fd;
    memset(st, 0, sizeof *st);
    st->st_mode = 0600;         // Linux の anon_inode（種類のビットなし）
    st->st_blksize = 4096;
}

// ---- epoll ----

int epoll_create1(int flags)
{
    if (flags & ~EPOLL_CLOEXEC)
        return epoll_fail(EINVAL);
    return epoll_make(K_EPOLL, false);
}

int epoll_create(int size)
{
    if (size <= 0)
        return epoll_fail(EINVAL);
    return epoll_make(K_EPOLL, false);
}

// lock の中で: o が epoll ep を（入れ子で）見張っているか（輪を作らない。Linux は ELOOP）
static bool watches(Obj *o, int ep, int depth)
{
    if (depth > 5)
        return true;
    for (int k = 0; k < o->n; k++) {
        if (o->items[k].fd == ep)
            return true;
        Obj *c = epoll_obj_locked(o->items[k].fd);
        if (c && c->kind == K_EPOLL && watches(c, ep, depth + 1))
            return true;
    }
    return false;
}

static Item new_item(int fd, const struct epoll_event *ev)
{
    return (Item){.fd = fd, .events = ev->events, .data = ev->data, .gen = io_count(fd) - 1};
}

// o の一覧に、もう 1 つ入る場所を作る（epoll_lock の中で）。0 か errno の値
static int grow_items(Obj *o)
{
    if (o->n < o->cap)
        return 0;
    if (o->cap >= ITEMS_MAX)
        return ENOSPC;
    int cap = o->cap ? o->cap * 2 : 16;
    malloc_kernel_begin();      // アプリのヒープはサービスの間に捨てられうるので、カーネル用から
    Item *items = realloc(o->items, (size_t)cap * sizeof(Item));
    malloc_kernel_end();
    if (!items)
        return ENOMEM;
    o->items = items;
    o->cap = cap;
    return 0;
}

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *ev)
{
    if (op != EPOLL_CTL_DEL && !ev)
        return epoll_fail(EFAULT);
    // 見張れる fd か（ふつうのファイルは EPERM。Linux と同じ）
    int t = vfs_fd_slot(fd);
    bool special = socket_is_fd(fd) || pipe_is_fd(fd) || epoll_is_fd(fd) || (t >= 0 && t < 3);
    if (!special)
        return epoll_fail(fd >= 0 && fd < VFS_MAX_FILES && vfs_fd_open(fd) ? EPERM : EBADF);
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(epfd);
    int r = 0;
    if (!o || o->kind != K_EPOLL) {
        r = o ? EINVAL : (epfd >= 0 && epfd < VFS_MAX_FILES && (vfs_fd_open(epfd) || socket_is_fd(epfd) ||
                                                                  pipe_is_fd(epfd)) ? EINVAL : EBADF);
        goto out;
    }
    if (fd == epfd) {
        r = EINVAL;
        goto out;
    }
    int at = -1;
    for (int k = 0; k < o->n; k++)
        if (o->items[k].fd == fd)
            at = k;
    switch (op) {
    case EPOLL_CTL_ADD: {
        if (at >= 0) {
            r = EEXIST;
            break;
        }
        Obj *c = epoll_obj_locked(fd);
        if (c && c->kind == K_EPOLL && watches(c, epfd, 0)) {
            r = ELOOP;
            break;
        }
        r = grow_items(o);
        if (!r)
            o->items[o->n++] = new_item(fd, ev);
        break;
    }
    case EPOLL_CTL_MOD:
        if (at < 0) {
            r = ENOENT;
            break;
        }
        o->items[at] = new_item(fd, ev);
        break;
    case EPOLL_CTL_DEL:
        if (at < 0) {
            r = ENOENT;
            break;
        }
        o->items[at] = o->items[--o->n];
        break;
    default:
        r = EINVAL;
    }
out:
    klock_release(&epoll_lock);
    return r ? epoll_fail(r) : 0;
}

// fd の今の様子（EPOLL* の形）。epoll と timerfd は lock の中で直接、ほかは poll と同じ調べ方
static uint32_t state_of(int fd, int depth);

static uint32_t epoll_has_ready(Obj *o, int depth)
{
    for (int k = 0; k < o->n; k++) {
        Item *it = &o->items[k];
        if (it->off)
            continue;
        uint32_t want = (it->events & (EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLPRI)) | EPOLLERR | EPOLLHUP;
        if (state_of(it->fd, depth + 1) & want)
            return EPOLLIN;
    }
    return 0;
}

static uint32_t state_of(int fd, int depth)
{
    Obj *c = epoll_obj_locked(fd);
    if (c && c->kind == K_TIMER) {
        timerfd_advance(c);
        return c->expired ? EPOLLIN | EPOLLRDNORM : 0;
    }
    if (c && c->kind == K_EPOLL)
        return depth < 5 ? epoll_has_ready(c, depth) : 0;
    int ev = fd_poll_events(fd);
    if (ev & POLLNVAL)
        return 0;
    // poll の値は epoll と同じ（POLLIN 1・POLLOUT 4・POLLERR 8・POLLHUP 0x10・POLLRDHUP 0x2000 など）
    return (uint32_t)ev;
}

// lock の中で: fd に届いたものの数（EPOLLET。ソケット・pipe・timerfd）
static uint32_t arrivals(int fd)
{
    Obj *c = epoll_obj_locked(fd);
    if (c)
        return c->fired;
    if (socket_is_fd(fd))
        return socket_events(fd);
    if (pipe_is_fd(fd))
        return pipe_events(fd);
    return 0;
}

// lock の中で: 知らせるものを events に集める
static int collect(Obj *o, struct epoll_event *events, int max)
{
    int got = 0;
    int n = o->n;
    for (int step = 0; step < n && got < max; step++) {
        int k = (o->next + step) % n;
        Item *it = &o->items[k];
        if (it->off)
            continue;
        uint32_t want = (it->events & (EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLPRI | EPOLLRDNORM | EPOLLRDBAND |
                                       EPOLLWRNORM | EPOLLWRBAND)) | EPOLLERR | EPOLLHUP;
        uint32_t now = state_of(it->fd, 0) & want;
        uint32_t give = now;
        uint32_t arr = 0;
        if (it->events & EPOLLET) {
            arr = arrivals(it->fd);
            if (io_count(it->fd) == it->gen && arr == it->arr)
                give = now & ~it->last;     // 何も届かず読み書きもしていなければ、新しく用意できたものだけ
            it->last = now;
        }
        if (!give)
            continue;
        if (it->events & EPOLLET) {
            give = now;                     // 知らせるときは、今の様子を全部（Linux と同じ）
            it->gen = io_count(it->fd);
            it->arr = arr;
        }
        events[got].events = give;
        events[got].data = it->data;
        got++;
        if (it->events & EPOLLONESHOT)
            it->off = true;
    }
    if (n)
        o->next = (o->next + 1) % n;
    return got;
}

int epoll_pwait(int epfd, struct epoll_event *events, int max, int timeout, const sigset_t *ss)
{
    if (max <= 0)
        return epoll_fail(EINVAL);
    if (!events)
        return epoll_fail(EFAULT);
    pthr_cancel_point();
    signal_check();         // 待たない epoll_wait だけを繰り返すプログラムにもシグナルを渡す
    sigset_t old;
    if (ss)
        sigprocmask(SIG_SETMASK, ss, &old);
    uint64_t end = timeout > 0 ? timer_count() + count_of_ns((uint64_t)timeout * 1000000) : 0;
    uint32_t sigs = signal_delivered();
    int r;
    for (;;) {
        klock_acquire(&epoll_lock);
        Obj *o = epoll_obj_locked(epfd);
        if (!o || o->kind != K_EPOLL) {
            klock_release(&epoll_lock);
            r = epoll_fail(o ? EINVAL : EBADF);
            break;
        }
        r = collect(o, events, max);
        klock_release(&epoll_lock);
        if (r > 0 || timeout == 0 || (timeout > 0 && timer_count() >= end))
            break;
        cpu_wait();
        pthr_cancel_point();
        if (signal_delivered() != sigs) {
            r = epoll_fail(EINTR);
            break;
        }
    }
    if (ss) {
        int e = errno;
        sigprocmask(SIG_SETMASK, &old, nullptr);
        errno = e;
    }
    return r;
}

int epoll_wait(int epfd, struct epoll_event *events, int max, int timeout)
{
    return epoll_pwait(epfd, events, max, timeout, nullptr);
}

bool epoll_fd_ready(int fd, bool *readable)
{
    if (!epoll_is_fd(fd))
        return false;
    klock_acquire(&epoll_lock);
    *readable = state_of(fd, 0) & EPOLLIN;
    klock_release(&epoll_lock);
    return true;
}
