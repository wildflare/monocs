// epoll と timerfd（2026-12-04。Linux のサーバーのプログラムを、ソースのまま動かすため）。
//   - epoll: 見張る fd の一覧を持ち、epoll_wait は poll と同じ調べ方（os/libc/select.c の fd_poll_events）を繰り返す。
//     何も起きていなければ、次の割り込み・受信まで眠る（コア 1〜3 のスレッドでは cpu_wait の wfe）
//   - EPOLLET（エッジ）: 前に知らせた後に、新しく届いたもの（データ・接続・閉じた・満了。socket_events など）があるか、
//     その fd を読み書きしたか（epoll_note_io）、用意できていない状態を見たときだけ、もう一度知らせる
//   - EPOLLONESHOT: 知らせたら、EPOLL_CTL_MOD まで止める。EPOLLEXCLUSIVE・EPOLLWAKEUP は受け付けるだけ
//   - 閉じた fd は、すべての epoll から外す（Linux と同じ。vfs_fd_put_socket から epoll_forget）
//   - ふつうのファイルは EPERM（Linux と同じ）。ソケット・pipe・timerfd・ほかの epoll・端末（fd 0〜2）を見張れる
//   - timerfd: 満了の時刻と繰り返しの間隔を時計の数（timer_count）で持ち、読むとき・調べるときに数える。読むと
//     満了の数（uint64_t）。CLOCK_REALTIME の絶対時刻は、設定したときに MONOTONIC に直す（後で時計を合わせ直しても
//     ずらさない）
//   - fd はファイル・ソケットと同じ番号の並び（vfs_fd_take_socket）。アプリ・サービスの終わりに閉じる（epoll_close_owner）
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "../api/include/poll.h"
#include "../api/include/sys/epoll.h"
#include "../api/include/sys/timerfd.h"
#include "epoll_os.h"
#include "signal_os.h"
#include "socket_os.h"
#include "pipe_os.h"
#include "heap.h"
#include "../fs/vfs.h"
#include "../drivers/timer.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "../arch/aarch64/cpu.h"

int fd_poll_events(int fd);     // os/libc/select.c

#define OBJ_MAX     128         // 同時に開ける epoll と timerfd
#define ITEMS_MAX   4096        // 1 つの epoll が見張る fd

enum { K_EPOLL = 1, K_TIMER };

typedef struct {
    int fd;
    uint32_t events;            // 頼まれたもの（EPOLLIN など、EPOLLET・EPOLLONESHOT も）
    epoll_data_t data;
    bool off;                   // EPOLLONESHOT で知らせた（MOD まで止める）
    uint32_t last;              // EPOLLET: 前に知らせたもの（まだ用意できているもの）
    uint32_t gen;               // EPOLLET: 前に知らせたときの io_gen[fd]
    uint32_t arr;               // EPOLLET: 前に知らせたときの届いたものの数（arrivals）
} Item;

typedef struct {
    int kind;                   // 0 = 空き
    int owner;
    int fd;
    bool nonblock;
    // epoll
    Item *items;
    int n, cap;
    int next;                   // 次に調べ始める位置（maxevents より多く用意できているときの順番）
    // timerfd
    int clock;
    uint64_t due;               // 次の満了（timer_count。0 = 止まっている）
    uint64_t interval;          // 繰り返しの間隔（0 = 1 回だけ）
    uint64_t expired;           // まだ読まれていない満了の数
    uint32_t fired;             // 満了の通しの数（EPOLLET）
} Obj;

static Obj objs[OBJ_MAX];
static int16_t obj_at[VFS_MAX_FILES];       // fd → objs の番号 + 1
static uint32_t io_gen[VFS_MAX_FILES];      // fd を読み書きした回数（EPOLLET）
static struct klock lock = KLOCK_INIT;

static int fail(int e)
{
    errno = e;
    return -1;
}

// io_gen の番号（dup した番号は中身の枠。os/fs/vfs.h）
static int gen_ix(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= 0 && fd < VFS_MAX_FILES ? fd : 0;
}

static Obj *obj_locked(int fd)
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

static int make(int kind, bool nonblock)
{
    int fd = vfs_fd_take_socket();
    if (fd < 0)
        return fail(EMFILE);
    klock_acquire(&lock);
    for (int i = 0; i < OBJ_MAX; i++)
        if (!objs[i].kind) {
            objs[i] = (Obj){.kind = kind, .owner = svc_owner(), .fd = fd, .nonblock = nonblock};
            obj_at[fd] = (int16_t)(i + 1);
            io_gen[fd]++;
            klock_release(&lock);
            return fd;
        }
    klock_release(&lock);
    vfs_fd_put_socket(fd);
    return fail(ENFILE);
}

int epoll_fd_close(int fd)
{
    klock_acquire(&lock);
    Obj *o = obj_locked(fd);
    if (!o) {
        klock_release(&lock);
        return fail(EBADF);
    }
    Item *items = o->items;
    *o = (Obj){0};
    obj_at[fd] = 0;
    klock_release(&lock);
    free(items);
    vfs_fd_put_socket(fd);      // ほかの epoll からも外す（epoll_forget）
    cpu_wake_others();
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
    klock_acquire(&lock);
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
    klock_release(&lock);
}

int epoll_get_flags(int fd)
{
    klock_acquire(&lock);
    Obj *o = obj_locked(fd);
    int r = o ? O_RDWR | (o->nonblock ? O_NONBLOCK : 0) : fail(EBADF);
    klock_release(&lock);
    return r;
}

int epoll_set_flags(int fd, int flags)
{
    klock_acquire(&lock);
    Obj *o = obj_locked(fd);
    if (o)
        o->nonblock = (flags & O_NONBLOCK) != 0;
    klock_release(&lock);
    return o ? 0 : fail(EBADF);
}

void epoll_fstat(int fd, struct stat *st)
{
    (void)fd;
    memset(st, 0, sizeof *st);
    st->st_mode = 0600;         // Linux の anon_inode（種類のビットなし）
    st->st_blksize = 4096;
}

// ---- timerfd ----

static uint64_t ns_to_count(uint64_t ns)
{
    uint64_t f = timer_freq();
    return ns / 1000000000 * f + ns % 1000000000 * f / 1000000000;
}

static uint64_t count_to_ns(uint64_t c)
{
    uint64_t f = timer_freq();
    return c / f * 1000000000 + c % f * 1000000000 / f;
}

static uint64_t ts_ns(const struct timespec *t)
{
    return (uint64_t)t->tv_sec * 1000000000ull + (uint64_t)t->tv_nsec;
}

static struct timespec ns_ts(uint64_t ns)
{
    return (struct timespec){(time_t)(ns / 1000000000), (long)(ns % 1000000000)};
}

// lock の中で: 今までの満了を数える
static void timer_advance(Obj *o)
{
    if (!o->due)
        return;
    uint64_t now = timer_count();
    if (now < o->due)
        return;
    if (o->interval) {
        uint64_t k = (now - o->due) / o->interval + 1;
        o->expired += k;
        o->due += k * o->interval;
    } else {
        o->expired++;
        o->due = 0;
    }
    o->fired++;
}

static bool clock_ok(clockid_t c)
{
    return c == CLOCK_MONOTONIC || c == CLOCK_REALTIME || c == CLOCK_BOOTTIME;
}

int timerfd_create(clockid_t clockid, int flags)
{
    if (!clock_ok(clockid) || (flags & ~(TFD_NONBLOCK | TFD_CLOEXEC)))
        return fail(EINVAL);
    int fd = make(K_TIMER, flags & TFD_NONBLOCK);
    if (fd >= 0)
        objs[obj_at[fd] - 1].clock = clockid;
    return fd;
}

static void get_value(Obj *o, struct itimerspec *cur)
{
    uint64_t now = timer_count();
    cur->it_interval = ns_ts(count_to_ns(o->interval));
    cur->it_value = ns_ts(o->due && o->due > now ? count_to_ns(o->due - now) : o->due ? 1 : 0);
}

int timerfd_settime(int fd, int flags, const struct itimerspec *nv, struct itimerspec *old)
{
    if (!nv)
        return fail(EFAULT);
    if (nv->it_value.tv_nsec < 0 || nv->it_value.tv_nsec >= 1000000000 || nv->it_interval.tv_nsec < 0 ||
        nv->it_interval.tv_nsec >= 1000000000 || nv->it_value.tv_sec < 0 || nv->it_interval.tv_sec < 0 ||
        (flags & ~(TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET)))
        return fail(EINVAL);
    // 絶対時刻: 時計の今との差に直す（ロックの外で clock_gettime）
    uint64_t rel = ts_ns(&nv->it_value);
    bool armed = rel != 0;
    klock_acquire(&lock);
    Obj *o = obj_locked(fd);
    int clk = o && o->kind == K_TIMER ? o->clock : -1;
    klock_release(&lock);
    if (clk < 0)
        return fail(o ? EINVAL : EBADF);
    if (armed && (flags & TFD_TIMER_ABSTIME)) {
        struct timespec now;
        clock_gettime(clk == CLOCK_REALTIME ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now);
        uint64_t n = ts_ns(&now);
        rel = rel > n ? rel - n : 0;
    }
    klock_acquire(&lock);
    o = obj_locked(fd);
    if (!o || o->kind != K_TIMER) {
        klock_release(&lock);
        return fail(EBADF);
    }
    if (old)
        get_value(o, old);
    o->expired = 0;
    o->interval = ns_to_count(ts_ns(&nv->it_interval));
    o->due = armed ? timer_count() + ns_to_count(rel) : 0;
    if (armed && o->due == 0)
        o->due = 1;
    klock_release(&lock);
    return 0;
}

int timerfd_gettime(int fd, struct itimerspec *cur)
{
    klock_acquire(&lock);
    Obj *o = obj_locked(fd);
    if (!o || o->kind != K_TIMER) {
        klock_release(&lock);
        return fail(o ? EINVAL : EBADF);
    }
    timer_advance(o);
    get_value(o, cur);
    klock_release(&lock);
    return 0;
}

ssize_t epoll_fd_read(int fd, void *buf, size_t len)
{
    uint32_t sigs = signal_delivered_norestart();
    for (;;) {
        klock_acquire(&lock);
        Obj *o = obj_locked(fd);
        if (!o || o->kind != K_TIMER || len < sizeof(uint64_t)) {
            klock_release(&lock);
            return fail(o ? EINVAL : EBADF);
        }
        timer_advance(o);
        if (o->expired) {
            uint64_t v = o->expired;
            o->expired = 0;
            klock_release(&lock);
            memcpy(buf, &v, sizeof v);
            io_gen[gen_ix(fd)]++;
            return sizeof v;
        }
        bool nb = o->nonblock;
        klock_release(&lock);
        io_gen[gen_ix(fd)]++;
        if (nb)
            return fail(EAGAIN);
        cpu_wait();
        if (signal_delivered_norestart() != sigs)
            return fail(EINTR);
    }
}

// ---- epoll ----

int epoll_create1(int flags)
{
    if (flags & ~EPOLL_CLOEXEC)
        return fail(EINVAL);
    return make(K_EPOLL, false);
}

int epoll_create(int size)
{
    if (size <= 0)
        return fail(EINVAL);
    return make(K_EPOLL, false);
}

// lock の中で: o が epoll ep を（入れ子で）見張っているか（輪を作らない。Linux は ELOOP）
static bool watches(Obj *o, int ep, int depth)
{
    if (depth > 5)
        return true;
    for (int k = 0; k < o->n; k++) {
        if (o->items[k].fd == ep)
            return true;
        Obj *c = obj_locked(o->items[k].fd);
        if (c && c->kind == K_EPOLL && watches(c, ep, depth + 1))
            return true;
    }
    return false;
}

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *ev)
{
    if (op != EPOLL_CTL_DEL && !ev)
        return fail(EFAULT);
    // 見張れる fd か（ふつうのファイルは EPERM。Linux と同じ）
    int t = vfs_fd_slot(fd);
    bool special = socket_is_fd(fd) || pipe_is_fd(fd) || epoll_is_fd(fd) || (t >= 0 && t < 3);
    if (!special)
        return fail(fd >= 0 && fd < VFS_MAX_FILES && vfs_fd_open(fd) ? EPERM : EBADF);
    klock_acquire(&lock);
    Obj *o = obj_locked(epfd);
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
        Obj *c = obj_locked(fd);
        if (c && c->kind == K_EPOLL && watches(c, epfd, 0)) {
            r = ELOOP;
            break;
        }
        if (o->n == o->cap) {
            if (o->cap >= ITEMS_MAX) {
                r = ENOSPC;
                break;
            }
            int ncap = o->cap ? o->cap * 2 : 16;
            malloc_kernel_begin();      // アプリのヒープはサービスの間に捨てられうるので、カーネル用から
            Item *n = realloc(o->items, (size_t)ncap * sizeof(Item));
            malloc_kernel_end();
            if (!n) {
                r = ENOMEM;
                break;
            }
            o->items = n;
            o->cap = ncap;
        }
        o->items[o->n++] = (Item){.fd = fd, .events = ev->events, .data = ev->data, .gen = io_gen[gen_ix(fd)] - 1};
        break;
    }
    case EPOLL_CTL_MOD:
        if (at < 0) {
            r = ENOENT;
            break;
        }
        o->items[at] = (Item){.fd = fd, .events = ev->events, .data = ev->data, .gen = io_gen[gen_ix(fd)] - 1};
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
    klock_release(&lock);
    return r ? fail(r) : 0;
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
    Obj *c = obj_locked(fd);
    if (c && c->kind == K_TIMER) {
        timer_advance(c);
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
    Obj *c = obj_locked(fd);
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
            if (io_gen[gen_ix(it->fd)] == it->gen && arr == it->arr)
                give = now & ~it->last;     // 何も届かず読み書きもしていなければ、新しく用意できたものだけ
            it->last = now;
        }
        if (!give)
            continue;
        if (it->events & EPOLLET) {
            give = now;                     // 知らせるときは、今の様子を全部（Linux と同じ）
            it->gen = io_gen[gen_ix(it->fd)];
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
        return fail(EINVAL);
    if (!events)
        return fail(EFAULT);
    sigset_t old;
    if (ss)
        sigprocmask(SIG_SETMASK, ss, &old);
    uint64_t end = timeout > 0 ? timer_count() + ns_to_count((uint64_t)timeout * 1000000) : 0;
    uint32_t sigs = signal_delivered();
    int r;
    for (;;) {
        klock_acquire(&lock);
        Obj *o = obj_locked(epfd);
        if (!o || o->kind != K_EPOLL) {
            klock_release(&lock);
            r = fail(o ? EINVAL : EBADF);
            break;
        }
        r = collect(o, events, max);
        klock_release(&lock);
        if (r > 0 || timeout == 0 || (timeout > 0 && timer_count() >= end))
            break;
        cpu_wait();
        if (signal_delivered() != sigs) {
            r = fail(EINTR);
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
    klock_acquire(&lock);
    *readable = state_of(fd, 0) & EPOLLIN;
    klock_release(&lock);
    return true;
}
