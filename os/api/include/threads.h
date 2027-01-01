// threads.h: C11・C23 のスレッド（Monocs。中身は pthread と同じもの: os/libc/threads.c）
//
//   thrd_t t;
//   thrd_create(&t, work, arg);   // int work(void *arg)
//   thrd_join(t, &result);
//
// スレッドの数やコアの割り当ては pthread.h と同じ。定数の値は glibc と同じ
#pragma once

#include "pthread.h"
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#if __STDC_VERSION__ < 202000L && !defined(__cplusplus)
#define thread_local _Thread_local
#endif

enum { thrd_success = 0, thrd_busy = 1, thrd_error = 2, thrd_nomem = 3, thrd_timedout = 4 };
enum { mtx_plain = 0, mtx_recursive = 1, mtx_timed = 2 };

typedef pthread_t thrd_t;
typedef int (*thrd_start_t)(void *);
typedef pthread_mutex_t mtx_t;
typedef pthread_cond_t cnd_t;
typedef pthread_key_t tss_t;
typedef void (*tss_dtor_t)(void *);
#define TSS_DTOR_ITERATIONS 4

#ifndef ONCE_FLAG_INIT
typedef pthread_once_t once_flag;
#define ONCE_FLAG_INIT PTHREAD_ONCE_INIT
void call_once(once_flag *flag, void (*fn)(void));
#endif

int thrd_create(thrd_t *thr, thrd_start_t fn, void *arg);
int thrd_equal(thrd_t a, thrd_t b);
thrd_t thrd_current(void);
int thrd_sleep(const struct timespec *duration, struct timespec *remaining);
__attribute__((noreturn)) void thrd_exit(int res);
int thrd_detach(thrd_t thr);
int thrd_join(thrd_t thr, int *res);
void thrd_yield(void);

int mtx_init(mtx_t *mtx, int type);
int mtx_lock(mtx_t *mtx);
int mtx_timedlock(mtx_t *mtx, const struct timespec *abstime);
int mtx_trylock(mtx_t *mtx);
int mtx_unlock(mtx_t *mtx);
void mtx_destroy(mtx_t *mtx);

int cnd_init(cnd_t *cond);
int cnd_signal(cnd_t *cond);
int cnd_broadcast(cnd_t *cond);
int cnd_wait(cnd_t *cond, mtx_t *mtx);
int cnd_timedwait(cnd_t *cond, mtx_t *mtx, const struct timespec *abstime);
void cnd_destroy(cnd_t *cond);

int tss_create(tss_t *key, tss_dtor_t dtor);
void *tss_get(tss_t key);
int tss_set(tss_t key, void *val);
void tss_delete(tss_t key);

#ifdef __cplusplus
}
#endif
