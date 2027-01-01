// pthread の中だけの宣言: pthread.c・pthread_wait.c・pthread_sync.c・pthread_rwlock.c・pthread_sched.c
// ほかの部分は pthread_os.h を読む

#pragma once

#include <setjmp.h>
#include <stdatomic.h>
#include "../api/include/pthread.h"

// pthread_cancel の様子
typedef struct {
    atomic_bool pending;    // 取り消しを頼まれた
    int state, type;        // PTHREAD_CANCEL_ENABLE・DISABLE、DEFERRED・ASYNCHRONOUS
} Cancel;

typedef struct {
    volatile int state;
    pthread_t id;
    int core;
    int level;          // 作ったアプリの入れ子の深さ
    bool detached;
    void *(*start)(void *);
    void *arg;
    void *ret;
    jmp_buf exit_jb;    // pthread_exit で戻るところ（そのコアのスタックの上）
    void *keys[PTHREAD_KEYS_MAX];
    char name[16];
    uint64_t fp;        // 作ったスレッドの浮動小数点の状態（丸めの向き。POSIX: 受け継ぐ）
    struct _pthread_cleanup_buffer *cleanup;    // pthread_cleanup_push したもの（新しい順）
    Cancel cancel;
    int policy, prio;   // pthread_setschedparam で覚えたもの（効き目はない。下の「優先度」）
} Thr;

#define MAIN_ID ((pthread_t)1)
// ---- pthread.c ----
void pthr_table_take(void);
void pthr_table_give(void);
Thr *pthr_find(pthread_t id);
Thr *self_thr(void);
int pthr_self_tag(void);
bool pthr_cancel_due(void);     // 取り消しを頼まれていて、受け付けるか（待つのをやめて片付けるために）

// ---- pthread_wait.c ----
void pthr_wake(void);
unsigned pthr_wake_mark(void);
void pthr_wait_change(unsigned mark);
bool pthr_past(const struct timespec *abstime, int clock);
void pthr_wait_timed(const struct timespec *abstime, unsigned mark);

// ---- pthread_sched.c ----
extern int pthr_main_policy, pthr_main_prio;
