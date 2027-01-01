// POSIX のセマフォ（sem_init など。待ち方は pthread_wait.c と同じ）

#define _GNU_SOURCE
#include <errno.h>
#include "../api/include/semaphore.h"
#include "../kernel/spin.h"
#include "pthread_int.h"
#include "pthread_os.h"
#include "signal_os.h"

static atomic_uint *cell(sem_t *s)
{
    return (atomic_uint *)(void *)&s->value;
}

static int fail(int e)
{
    errno = e;
    return -1;
}

int sem_init(sem_t *s, int, unsigned value)
{
    if (value > SEM_VALUE_MAX)
        return fail(EINVAL);
    s->value = value;
    return 0;
}

int sem_destroy(sem_t *)
{
    return 0;
}

static bool take(sem_t *s)
{
    unsigned v = atomic_load_explicit(cell(s), memory_order_relaxed);
    while (v > 0)
        if (atomic_compare_exchange_weak_explicit(cell(s), &v, v - 1, memory_order_acquire, memory_order_relaxed))
            return true;
    return false;
}

int sem_trywait(sem_t *s)
{
    return take(s) ? 0 : fail(EAGAIN);
}

// 待つ間に SA_RESTART のないシグナルの関数が呼ばれたら EINTR（Linux と同じ）
static int wait_until(sem_t *s, const struct timespec *abstime)
{
    uint32_t sig = signal_delivered_norestart();
    for (;;) {
        pthr_cancel_point();
        unsigned mark = pthr_wake_mark();
        if (take(s))
            return 0;
        if (abstime && (abstime->tv_nsec < 0 || abstime->tv_nsec >= 1000000000))
            return fail(EINVAL);
        if (pthr_past(abstime, CLOCK_REALTIME))
            return fail(ETIMEDOUT);
        if (cpu_id() == 0 && signal_delivered_norestart() != sig)
            return fail(EINTR);
        pthr_wait_timed(abstime, mark);
    }
}

int sem_wait(sem_t *s)
{
    return wait_until(s, nullptr);
}

int sem_timedwait(sem_t *s, const struct timespec *abstime)
{
    return wait_until(s, abstime);
}

int sem_post(sem_t *s)
{
    unsigned v = atomic_load_explicit(cell(s), memory_order_relaxed);
    do {
        if (v >= SEM_VALUE_MAX)
            return fail(EOVERFLOW);
    } while (!atomic_compare_exchange_weak_explicit(cell(s), &v, v + 1, memory_order_release, memory_order_relaxed));
    pthr_wake();
    return 0;
}

int sem_getvalue(sem_t *s, int *value)
{
    *value = (int)atomic_load_explicit(cell(s), memory_order_acquire);
    return 0;
}
