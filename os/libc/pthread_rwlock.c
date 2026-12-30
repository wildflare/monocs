// pthread の読み書きのロック・バリア・スピンロック

#define _GNU_SOURCE
#include <errno.h>
#include "../kernel/spin.h"
#include "pthread_int.h"

// ---- 読み書きのロック・バリア・スピンロック ----

int pthread_rwlock_init(pthread_rwlock_t *rw, const pthread_rwlockattr_t *)
{
    rw->state = 0;
    return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *rw)
{
    return rw->state ? EBUSY : 0;
}

static bool rw_try_read(pthread_rwlock_t *rw)
{
    int s = atomic_load_explicit((atomic_int *)(void *)&rw->state, memory_order_relaxed);
    return s >= 0 && atomic_compare_exchange_weak_explicit((atomic_int *)(void *)&rw->state, &s, s + 1,
                                                           memory_order_acquire, memory_order_relaxed);
}

static bool rw_try_write(pthread_rwlock_t *rw)
{
    int s = 0;
    return atomic_compare_exchange_strong_explicit((atomic_int *)(void *)&rw->state, &s, -1, memory_order_acquire,
                                                   memory_order_relaxed);
}

int pthread_rwlock_rdlock(pthread_rwlock_t *rw)
{
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (rw_try_read(rw))
            break;
        pthr_wait_change(mark);
    }
    return 0;
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t *rw)
{
    for (int i = 0; i < 4; i++)     // weak の CAS は、ほかのものに当たらなくても失敗することがある
        if (rw_try_read(rw))
            return 0;
    return EBUSY;
}

int pthread_rwlock_wrlock(pthread_rwlock_t *rw)
{
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (rw_try_write(rw))
            break;
        pthr_wait_change(mark);
    }
    return 0;
}

int pthread_rwlock_trywrlock(pthread_rwlock_t *rw)
{
    return rw_try_write(rw) ? 0 : EBUSY;
}

int pthread_rwlock_unlock(pthread_rwlock_t *rw)
{
    int s = atomic_load_explicit((atomic_int *)(void *)&rw->state, memory_order_relaxed);
    if (s == -1)
        atomic_store_explicit((atomic_int *)(void *)&rw->state, 0, memory_order_release);
    else if (s > 0)
        atomic_fetch_sub_explicit((atomic_int *)(void *)&rw->state, 1, memory_order_release);
    else
        return EPERM;
    pthr_wake();
    return 0;
}

int pthread_barrier_init(pthread_barrier_t *b, const pthread_barrierattr_t *, unsigned count)
{
    if (count == 0)
        return EINVAL;
    *b = (pthread_barrier_t){count, 0, 0};
    return 0;
}

int pthread_barrier_destroy(pthread_barrier_t *)
{
    return 0;
}

int pthread_barrier_wait(pthread_barrier_t *b)
{
    unsigned phase = atomic_load_explicit((atomic_uint *)(void *)&b->phase, memory_order_acquire);
    unsigned n = atomic_fetch_add_explicit((atomic_uint *)(void *)&b->waiting, 1, memory_order_acq_rel) + 1;
    if (n == b->count) {
        atomic_store_explicit((atomic_uint *)(void *)&b->waiting, 0, memory_order_relaxed);
        atomic_fetch_add_explicit((atomic_uint *)(void *)&b->phase, 1, memory_order_release);
        pthr_wake();
        return PTHREAD_BARRIER_SERIAL_THREAD;
    }
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (atomic_load_explicit((atomic_uint *)(void *)&b->phase, memory_order_acquire) != phase)
            break;
        pthr_wait_change(mark);
    }
    return 0;
}

int pthread_spin_init(pthread_spinlock_t *s, int)
{
    *s = 0;
    return 0;
}

int pthread_spin_destroy(pthread_spinlock_t *)
{
    return 0;
}

int pthread_spin_lock(pthread_spinlock_t *s)
{
    int expected = 0;
    SpinWait w = {0};
    while (!atomic_compare_exchange_weak_explicit((atomic_int *)(void *)s, &expected, 1, memory_order_acquire,
                                                  memory_order_relaxed)) {
        expected = 0;
        do                      // 待つ間は読むだけ（os/kernel/spin.h）
            cpu_relax_wait(&w);
        while (atomic_load_explicit((atomic_int *)(void *)s, memory_order_relaxed));
    }
    return 0;
}

int pthread_spin_trylock(pthread_spinlock_t *s)
{
    int expected = 0;
    return atomic_compare_exchange_strong_explicit((atomic_int *)(void *)s, &expected, 1, memory_order_acquire,
                                                   memory_order_relaxed) ? 0 : EBUSY;
}

int pthread_spin_unlock(pthread_spinlock_t *s)
{
    atomic_store_explicit((atomic_int *)(void *)s, 0, memory_order_release);
    return 0;
}
