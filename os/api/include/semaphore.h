// semaphore.h: POSIX のセマフォ（Monocs。os/libc/semaphore.c）。名前を付けたもの（sem_open）はない:
// 同時に動くプログラムは 1 つなので、プログラムの間で分け合う相手がいない
#pragma once

#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    volatile unsigned value;
} sem_t;

#define SEM_VALUE_MAX 0x7fffffff
#define SEM_FAILED ((sem_t *)0)

int sem_init(sem_t *sem, int pshared, unsigned value);
int sem_destroy(sem_t *sem);
int sem_wait(sem_t *sem);
int sem_trywait(sem_t *sem);
int sem_timedwait(sem_t *sem, const struct timespec *abstime);
int sem_post(sem_t *sem);           // シグナルの関数の中からも呼べる
int sem_getvalue(sem_t *sem, int *value);

#ifdef __cplusplus
}
#endif
