// pthread の mutex と条件変数

#define _GNU_SOURCE
#include <errno.h>
#include "../kernel/spin.h"
#include "pthread_int.h"
#include "pthread_os.h"

// ---- mutex ----

int pthread_mutexattr_init(pthread_mutexattr_t *attr)
{
    attr->type = PTHREAD_MUTEX_DEFAULT;
    return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t *)
{
    return 0;
}

int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type)
{
    if (type < PTHREAD_MUTEX_NORMAL || type > PTHREAD_MUTEX_ERRORCHECK)
        return EINVAL;
    attr->type = type;
    return 0;
}

int pthread_mutexattr_gettype(const pthread_mutexattr_t *attr, int *type)
{
    *type = attr->type;
    return 0;
}

int pthread_mutexattr_setpshared(pthread_mutexattr_t *, int pshared)
{
    return pshared == PTHREAD_PROCESS_PRIVATE || pshared == PTHREAD_PROCESS_SHARED ? 0 : EINVAL;
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr)
{
    *m = (pthread_mutex_t){0, 0, 0, attr ? attr->type : PTHREAD_MUTEX_DEFAULT};
    return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{
    return m->lock ? EBUSY : 0;
}

static bool try_take(pthread_mutex_t *m)
{
    int expected = 0;
    if (!atomic_compare_exchange_strong_explicit((atomic_int *)(void *)&m->lock, &expected, 1,
                                                 memory_order_acquire, memory_order_relaxed))
        return false;
    m->owner = pthr_self_tag();
    m->count = 1;
    return true;
}

// 持っているときの扱い（重ねて取る・誤り）。0 なら取れた、-1 なら普通に待つ、ほかは誤りの番号
static int relock(pthread_mutex_t *m)
{
    if (m->lock && m->owner == pthr_self_tag()) {
        if (m->type == PTHREAD_MUTEX_RECURSIVE) {
            m->count++;
            return 0;
        }
        if (m->type == PTHREAD_MUTEX_ERRORCHECK)
            return EDEADLK;
    }
    return -1;
}

static int mutex_lock(pthread_mutex_t *m, const struct timespec *abstime)
{
    int r = relock(m);
    if (r >= 0)
        return r;
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (try_take(m))
            return 0;
        if (pthr_past(abstime, CLOCK_REALTIME))
            return ETIMEDOUT;
        pthr_wait_timed(abstime, mark);
    }
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
    return mutex_lock(m, nullptr);
}

int pthread_mutex_timedlock(pthread_mutex_t *m, const struct timespec *abstime)
{
    return mutex_lock(m, abstime);
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
    int r = relock(m);
    if (r == 0)
        return 0;
    return try_take(m) ? 0 : EBUSY;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
    if (m->type != PTHREAD_MUTEX_NORMAL && (!m->lock || m->owner != pthr_self_tag()))
        return EPERM;
    if (m->type == PTHREAD_MUTEX_RECURSIVE && --m->count > 0)
        return 0;
    m->owner = 0;
    m->count = 0;
    atomic_store_explicit((atomic_int *)(void *)&m->lock, 0, memory_order_release);
    pthr_wake();
    return 0;
}

// ---- 条件変数 ----

int pthread_condattr_init(pthread_condattr_t *attr)
{
    attr->clock = CLOCK_REALTIME;
    return 0;
}

int pthread_condattr_destroy(pthread_condattr_t *)
{
    return 0;
}

int pthread_condattr_setclock(pthread_condattr_t *attr, int clock)
{
    if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)
        return EINVAL;
    attr->clock = clock;
    return 0;
}

int pthread_condattr_setpshared(pthread_condattr_t *, int pshared)
{
    return pshared == PTHREAD_PROCESS_PRIVATE || pshared == PTHREAD_PROCESS_SHARED ? 0 : EINVAL;
}

int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr)
{
    *c = (pthread_cond_t){0, attr ? attr->clock : CLOCK_REALTIME};
    return 0;
}

int pthread_cond_destroy(pthread_cond_t *)
{
    return 0;
}

// 知らせ（seq が変わる）を待つ。知らせは待っているもの全部を起こす（POSIX が認める、余分に起きる場合）
static int cond_wait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime)
{
    unsigned seq = atomic_load_explicit((atomic_uint *)(void *)&c->seq, memory_order_acquire);
    int count = m->count;       // 重ねて取った mutex も、いったん全部外す
    m->count = 1;
    pthread_mutex_unlock(m);
    int r = 0;
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (pthr_cancel_due())
            break;      // mutex を取り直してから終わる（POSIX）
        if (atomic_load_explicit((atomic_uint *)(void *)&c->seq, memory_order_acquire) != seq)
            break;
        if (pthr_past(abstime, c->clock)) {
            r = ETIMEDOUT;
            break;
        }
        pthr_wait_timed(abstime, mark);
    }
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (try_take(m))
            break;
        pthr_wait_change(mark);
    }
    m->count = count;
    pthr_cancel_point();
    return r;
}

int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    return cond_wait(c, m, nullptr);
}

int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime)
{
    return cond_wait(c, m, abstime);
}

int pthread_cond_signal(pthread_cond_t *c)
{
    atomic_fetch_add_explicit((atomic_uint *)(void *)&c->seq, 1, memory_order_release);
    pthr_wake();
    return 0;
}

int pthread_cond_broadcast(pthread_cond_t *c)
{
    return pthread_cond_signal(c);
}
