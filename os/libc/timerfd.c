// timerfd（2026-12-04。epoll.c と同じ表・同じロック）: 満了の時刻と繰り返しの間隔を時計の数（timer_count）で持ち、読むとき・
// 調べるときに数える。読むと満了の数（uint64_t）。CLOCK_REALTIME の絶対時刻は、設定したときに MONOTONIC に直す（後で
// 時計を合わせ直してもずらさない）

#define _GNU_SOURCE
#include <string.h>
#include <time.h>
#include "../api/include/sys/timerfd.h"
#include "epoll_int.h"
#include "signal_os.h"
#include "pthread_os.h"
#include "timeconv.h"
#include "cpu.h"

// lock の中で: 今までの満了を数える
void timerfd_advance(Obj *o)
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
        return epoll_fail(EINVAL);
    int fd = epoll_make(K_TIMER, flags & TFD_NONBLOCK);
    if (fd >= 0) {
        klock_acquire(&epoll_lock);
        epoll_obj_locked(fd)->clock = clockid;
        klock_release(&epoll_lock);
    }
    return fd;
}

static void get_value(Obj *o, struct itimerspec *cur)
{
    uint64_t now = timer_count();
    cur->it_interval = ns_timespec(ns_of_count(o->interval));
    cur->it_value = ns_timespec(o->due && o->due > now ? ns_of_count(o->due - now) : o->due ? 1 : 0);
}

int timerfd_settime(int fd, int flags, const struct itimerspec *nv, struct itimerspec *old)
{
    if (!nv)
        return epoll_fail(EFAULT);
    if (!timespec_ok(&nv->it_value) || !timespec_ok(&nv->it_interval) || nv->it_value.tv_sec < 0 || nv->it_interval.tv_sec < 0 ||
        (flags & ~(TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET)))
        return epoll_fail(EINVAL);
    // 絶対時刻: 時計の今との差に直す（ロックの外で clock_gettime）
    uint64_t rel = timespec_ns(&nv->it_value);
    bool armed = rel != 0;
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(fd);
    int clk = o && o->kind == K_TIMER ? o->clock : -1;
    klock_release(&epoll_lock);
    if (clk < 0)
        return epoll_fail(o ? EINVAL : EBADF);
    if (armed && (flags & TFD_TIMER_ABSTIME)) {
        struct timespec now;
        clock_gettime(clk == CLOCK_REALTIME ? CLOCK_REALTIME : CLOCK_MONOTONIC, &now);
        uint64_t n = timespec_ns(&now);
        rel = rel > n ? rel - n : 0;
    }
    klock_acquire(&epoll_lock);
    o = epoll_obj_locked(fd);
    if (!o || o->kind != K_TIMER) {
        klock_release(&epoll_lock);
        return epoll_fail(EBADF);
    }
    if (old)
        get_value(o, old);
    o->expired = 0;
    o->interval = count_of_ns(timespec_ns(&nv->it_interval));
    o->due = armed ? timer_count() + count_of_ns(rel) : 0;
    if (armed && o->due == 0)
        o->due = 1;
    klock_release(&epoll_lock);
    return 0;
}

int timerfd_gettime(int fd, struct itimerspec *cur)
{
    klock_acquire(&epoll_lock);
    Obj *o = epoll_obj_locked(fd);
    if (!o || o->kind != K_TIMER) {
        klock_release(&epoll_lock);
        return epoll_fail(o ? EINVAL : EBADF);
    }
    timerfd_advance(o);
    get_value(o, cur);
    klock_release(&epoll_lock);
    return 0;
}

ssize_t epoll_fd_read(int fd, void *buf, size_t len)
{
    uint32_t sigs = signal_delivered_norestart();
    for (;;) {
        klock_acquire(&epoll_lock);
        Obj *o = epoll_obj_locked(fd);
        if (!o || o->kind != K_TIMER || len < sizeof(uint64_t)) {
            klock_release(&epoll_lock);
            return epoll_fail(o ? EINVAL : EBADF);
        }
        timerfd_advance(o);
        if (o->expired) {
            uint64_t v = o->expired;
            o->expired = 0;
            klock_release(&epoll_lock);
            memcpy(buf, &v, sizeof v);
            epoll_note_io(fd);
            return sizeof v;
        }
        bool nb = o->nonblock;
        klock_release(&epoll_lock);
        epoll_note_io(fd);
        if (nb)
            return epoll_fail(EAGAIN);
        cpu_wait();
        pthr_cancel_point();
        if (signal_delivered_norestart() != sigs)
            return epoll_fail(EINTR);
    }
}
