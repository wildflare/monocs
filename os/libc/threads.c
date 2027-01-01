// <threads.h>（C11 のスレッド）: pthread（pthread.c など）の上の薄い層。戻り値の形だけが違う

#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include "../api/include/threads.h"

static int result(int e)
{
    switch (e) {
    case 0:         return thrd_success;
    case ENOMEM:    return thrd_nomem;
    case ETIMEDOUT: return thrd_timedout;
    case EBUSY:     return thrd_busy;
    default:        return thrd_error;
    }
}

// int を返す関数を、ポインタを返す関数として動かす（AArch64 では、どちらも x0 で返る。上の半分は thrd_join が捨てる）
int thrd_create(thrd_t *thr, thrd_start_t fn, void *arg)
{
    return result(pthread_create(thr, nullptr, (void *(*)(void *))(uintptr_t)fn, arg));
}

int thrd_join(thrd_t thr, int *res)
{
    void *r;
    int e = pthread_join(thr, &r);
    if (e == 0 && res)
        *res = (int)(intptr_t)r;
    return result(e);
}

void thrd_exit(int res) { pthread_exit((void *)(intptr_t)res); }
int thrd_detach(thrd_t thr) { return result(pthread_detach(thr)); }
int thrd_equal(thrd_t a, thrd_t b) { return pthread_equal(a, b); }
thrd_t thrd_current(void) { return pthread_self(); }
void thrd_yield(void) { sched_yield(); }

// 0 = 眠り終えた、-1 = シグナルで起きた、ほかの負 = 誤り
int thrd_sleep(const struct timespec *duration, struct timespec *remaining)
{
    if (nanosleep(duration, remaining) == 0)
        return 0;
    return errno == EINTR ? -1 : -2;
}

int mtx_init(mtx_t *mtx, int type)
{
    if (type & ~(mtx_recursive | mtx_timed))
        return thrd_error;
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    if (type & mtx_recursive)
        pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    return result(pthread_mutex_init(mtx, &a));
}

int mtx_lock(mtx_t *mtx) { return result(pthread_mutex_lock(mtx)); }
int mtx_timedlock(mtx_t *mtx, const struct timespec *abstime) { return result(pthread_mutex_timedlock(mtx, abstime)); }
int mtx_trylock(mtx_t *mtx) { return result(pthread_mutex_trylock(mtx)); }
int mtx_unlock(mtx_t *mtx) { return result(pthread_mutex_unlock(mtx)); }
void mtx_destroy(mtx_t *mtx) { pthread_mutex_destroy(mtx); }

int cnd_init(cnd_t *cond) { return result(pthread_cond_init(cond, nullptr)); }
int cnd_signal(cnd_t *cond) { return result(pthread_cond_signal(cond)); }
int cnd_broadcast(cnd_t *cond) { return result(pthread_cond_broadcast(cond)); }
int cnd_wait(cnd_t *cond, mtx_t *mtx) { return result(pthread_cond_wait(cond, mtx)); }
int cnd_timedwait(cnd_t *cond, mtx_t *mtx, const struct timespec *t) { return result(pthread_cond_timedwait(cond, mtx, t)); }
void cnd_destroy(cnd_t *cond) { pthread_cond_destroy(cond); }

int tss_create(tss_t *key, tss_dtor_t dtor) { return result(pthread_key_create(key, dtor)); }
void *tss_get(tss_t key) { return pthread_getspecific(key); }
int tss_set(tss_t key, void *val) { return result(pthread_setspecific(key, val)); }
void tss_delete(tss_t key) { pthread_key_delete(key); }

void call_once(once_flag *flag, void (*fn)(void)) { pthread_once(flag, fn); }
