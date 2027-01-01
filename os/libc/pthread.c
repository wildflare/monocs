// POSIX のスレッド（os/api/include/pthread.h）。スレッド 1 つに空いたコアを 1 つまるごと渡す（スケジューラなし）。
//
// - スレッドの記録（Thr）はコアとは別に持つ（終わって join されていないものの戻り値を残すため）。コアの仕事は
//   os/kernel/smp.c の smp_run_thread（例外・exit をアプリ全体に広げる印付き）
// - 待つ関数は、条件を調べては wfe で眠る（mutex を外す・条件変数を知らせる・スレッドが終わるたびに sev で
//   起こす）。コア 0 はタイマーの割り込みでも起きるので、待っている間も Ctrl-C で止められ、シグナルの関数も呼ぶ
// - アプリが終わったら（app_call）、まだ動いているスレッドのコアは smp_abort_level で止まる。記録は
//   pthread_app_end で消す

#define _GNU_SOURCE
#include <errno.h>
#include <string.h>
#include "pthread_os.h"
#include "../kernel/app.h"
#include "../kernel/smp.h"
#include "../kernel/sched.h"
#include "../kernel/spin.h"
#include "../kernel/lock.h"
#include "../arch/aarch64/exception.h"
#include "board.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "cpu.h"
#include "../kernel/memory.h"
#include "heap.h"
#include "pthread_int.h"

#define MAX_THREADS 64
enum { T_FREE, T_RUNNING, T_DONE };

static Thr thr[MAX_THREADS];
static void *main_keys[PTHREAD_KEYS_MAX];       // main のスレッドの pthread_setspecific
static atomic_flag table_lock;
static pthread_t next_id = 1;                   // main は 1
static Cancel main_cancel;
atomic_bool pthr_cancel_used;
static struct _pthread_cleanup_buffer *main_cleanup;    // main のスレッドの pthread_cleanup_push
struct pthr_key {
    volatile bool used;
    int level;                  // 作ったアプリの入れ子の深さ（終わったら返す。サービスのものは 0）
    void (*destructor)(void *);
};

static struct pthr_key pthr_keys[PTHREAD_KEYS_MAX];

void pthr_table_take(void)
{
    sched_nopreempt_begin();    // 持っている間は交代しない（同じコアのスレッドが回って待たないように）
    spin_lock(&table_lock);
}

void pthr_table_give(void)
{
    spin_unlock(&table_lock);
    sched_nopreempt_end();
}

Thr *pthr_find(pthread_t id)
{
    for (int i = 0; i < MAX_THREADS; i++)
        if (thr[i].state != T_FREE && thr[i].id == id)
            return &thr[i];
    return nullptr;
}

Thr *self_thr(void)
{
    return cpu_id() == 0 ? nullptr : sched_self();     // そのコアで今動いているスレッド（os/kernel/sched.c）
}

int pthr_self_tag(void)
{
    Thr *t = self_thr();
    return t ? (int)(t - thr) + 2 : 1;  // mutex の持ち主（main は 1。同じコアに何本もありうる）
}

// ---- スレッド ----

static void run_destructors(Thr *t)
{
    for (int round = 0; round < 4; round++) {
        bool any = false;
        for (int k = 0; k < PTHREAD_KEYS_MAX; k++) {
            void *v = t->keys[k];
            if (v && pthr_keys[k].used && pthr_keys[k].destructor) {
                t->keys[k] = nullptr;
                pthr_keys[k].destructor(v);
                any = true;
            }
        }
        if (!any)
            break;
    }
}

static void trampoline(void *arg)
{
    Thr *t = arg;
    cpu_set_fp_state(t->fp);
    if (setjmp(t->exit_jb) == 0)
        t->ret = t->start(t->arg);
    t->cancel.state = PTHREAD_CANCEL_DISABLE;   // 終わりの片付けは途中でやめない
    run_destructors(t);
    pthr_table_take();
    if (t->detached)
        t->state = T_FREE;
    else
        t->state = T_DONE;
    pthr_table_give();
    pthr_wake();
}

// 大きさを頼まれていないスタック: Linux と同じ 8MB。ただし、空きの 1/16 まで。ここでは確保した分がすべて実メモリ
// なので（Linux は触った分だけ）、8MB のまま何十本も作ると使い切り、最後のほうが作れなかった（2026-12-22）
static size_t default_stack(void)
{
    size_t karena, kused, aarena, aused, total = memory_heap_end() - memory_heap_start();
    malloc_heap_info(&karena, &kused, &aarena, &aused);
    size_t left = total > kused + aused ? total - kused - aused : 0;
    size_t s = left / 16 & ~(size_t)0xFFFF;
    return s < 8u << 20 ? s : 8u << 20;         // 小さすぎれば、呼んだ側が 64KB にする
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start)(void *), void *arg)
{
    // 作れるのはアプリ（コア 0）とそのスレッドから（サービス（コア 3）からは作れない）
    if (!app_is_running() || (cpu_id() != 0 && !self_thr()))
        return EAGAIN;
    pthr_table_take();
    Thr *t = nullptr;
    for (int i = 0; i < MAX_THREADS && !t; i++)
        if (thr[i].state == T_FREE)
            t = &thr[i];
    if (!t) {
        pthr_table_give();
        return EAGAIN;
    }
    memset(t, 0, sizeof *t);
    t->state = T_RUNNING;
    t->id = ++next_id;
    t->level = app_depth();
    t->detached = attr && attr->detachstate == PTHREAD_CREATE_DETACHED;
    t->start = start;
    t->arg = arg;
    t->fp = cpu_fp_state();
    if (thread)
        *thread = t->id;
    pthr_table_give();
    sched_reap();   // 終わったスレッドのスタックを返す
    // 1. 空いたコアがあれば、そのコアを丸ごと（コアのスタックで、交代しない）。終わった直後のコアは少し待つ
    // 2. なければ、スレッドの少ないコアに足して交代で動かす（os/kernel/sched.c。2026-12-04）
    size_t stack = attr && attr->stacksize ? attr->stacksize : default_stack();
    if (stack < 64u << 10)
        stack = 64u << 10;
    for (int pass = 0; pass < 3; pass++) {
        for (int c = 1; c < SMP_MAX_CORES; c++) {
            if (sched_count(c) > 0)
                continue;
            if (pass == 1)
                for (int k = 0; k < 100000 && smp_busy(c); k++)
                    cpu_relax();
            t->core = c;
            if (sched_start_host(c, trampoline, t))
                return 0;
        }
        int best = -1;
        for (int c = 1; c < SMP_MAX_CORES; c++)
            if (sched_count(c) > 0 && (best < 0 || sched_count(c) < sched_count(best)))
                best = c;
        if (best > 0) {
            t->core = best;
            // スタックが取れなければ小さくしてみる（Linux の既定 8MB は、何十本も作るとヒープに入らない）
            for (size_t s = stack; s >= 64u << 10; s /= 2)
                if (sched_add(best, trampoline, t, s))
                    return 0;
        }
    }
    pthr_table_take();
    t->state = T_FREE;
    pthr_table_give();
    return EAGAIN;
}

int pthread_join(pthread_t id, void **retval)
{
    if (id == pthread_self())
        return EDEADLK;
    pthr_table_take();
    Thr *t = pthr_find(id);
    if (!t || t->detached) {
        pthr_table_give();
        return t ? EINVAL : ESRCH;
    }
    pthr_table_give();
    for (;;) {
        pthr_cancel_point();
        unsigned mark = pthr_wake_mark();
        if (t->state != T_RUNNING)
            break;
        pthr_wait_change(mark);
    }
    pthr_table_take();
    if (retval)
        *retval = t->ret;
    t->state = T_FREE;
    pthr_table_give();
    sched_reap();
    return 0;
}

int pthread_detach(pthread_t id)
{
    pthr_table_take();
    Thr *t = pthr_find(id);
    int r = 0;
    if (!t)
        r = ESRCH;
    else if (t->detached)
        r = EINVAL;
    else if (t->state == T_DONE)
        t->state = T_FREE;
    else
        t->detached = true;
    pthr_table_give();
    return r;
}

// 片付けの関数（pthread_cleanup_push・pop。pthread.h のマクロが呼ぶ）。pthread_exit が、新しい順に残りを呼ぶ
static struct _pthread_cleanup_buffer **cleanup_list(void)
{
    Thr *t = self_thr();
    return t ? &t->cleanup : &main_cleanup;
}

void _pthread_cleanup_push(struct _pthread_cleanup_buffer *b, void (*fn)(void *), void *arg)
{
    struct _pthread_cleanup_buffer **list = cleanup_list();
    *b = (struct _pthread_cleanup_buffer){fn, arg, *list};
    *list = b;
}

void _pthread_cleanup_pop(struct _pthread_cleanup_buffer *b, int execute)
{
    *cleanup_list() = b->prev;
    if (execute)
        b->fn(b->arg);
}

void pthread_exit(void *retval)
{
    Thr *t = self_thr();
    (t ? &t->cancel : &main_cancel)->state = PTHREAD_CANCEL_DISABLE;
    for (struct _pthread_cleanup_buffer *b; (b = *cleanup_list());)
        _pthread_cleanup_pop(b, 1);
    if (t) {
        t->ret = retval;
        longjmp(t->exit_jb, 1);
    }
    // main のスレッド: ほかのスレッドが終わるのを待ってから、アプリを終わらせる（Linux と同じ）
    for (;;) {
        unsigned mark = pthr_wake_mark();
        bool any = false;
        for (int i = 0; i < MAX_THREADS; i++)
            if (thr[i].state == T_RUNNING && thr[i].level >= app_depth())
                any = true;
        if (!any)
            break;
        pthr_wait_change(mark);
    }
    app_exit_with_handlers(0);
}

pthread_t pthread_self(void)
{
    Thr *t = self_thr();
    return t ? t->id : MAIN_ID;
}

int pthread_equal(pthread_t a, pthread_t b)
{
    return a == b;
}

// ---- 取り消し（pthread_cancel。2027-01-01） ----
// 頼まれたスレッドは、次の「取り消しを受け付ける所」（眠る・読む・待つ関数と pthread_testcancel。pthr_cancel_point）で、
// pthread_exit(PTHREAD_CANCELED) と同じに終わる。mutex を待つ間は受け付けない（POSIX）。ASYNCHRONOUS にしたコア 1〜3 の
// スレッドは、計算の途中でも割り込みで止める（OS のロックを持っていれば、外してから）

static Cancel *cancel_self(void)
{
    Thr *t = self_thr();
    return t ? &t->cancel : cpu_id() == 0 ? &main_cancel : nullptr;     // サービス・monocs_core_start は対象でない
}

bool pthr_cancel_due(void)
{
    if (!atomic_load_explicit(&pthr_cancel_used, memory_order_relaxed))
        return false;
    Cancel *c = cancel_self();
    return c && atomic_load(&c->pending) && c->state == PTHREAD_CANCEL_ENABLE && lock_depth(cpu_id()) == 0;
}

void pthr_cancel_act(void)
{
    if (pthr_cancel_due())
        pthread_exit(PTHREAD_CANCELED);
}

[[noreturn]] static void cancel_now(void)
{
    pthread_exit(PTHREAD_CANCELED);
}

void pthr_cancel_irq(uint64_t *elr)
{
    if (!atomic_load_explicit(&pthr_cancel_used, memory_order_relaxed))
        return;
    Thr *t = self_thr();
    if (!t || t->state != T_RUNNING || !atomic_load(&t->cancel.pending) || t->cancel.state != PTHREAD_CANCEL_ENABLE ||
        t->cancel.type != PTHREAD_CANCEL_ASYNCHRONOUS)
        return;
    if (!sched_can_interrupt()) {       // ロックの中: 1ms 後に見直す
        cpu_timer_set(cpu_counter() + cpu_counter_hz() / 1000);
        return;
    }
    t->cancel.state = PTHREAD_CANCEL_DISABLE;
    *elr = (uint64_t)cancel_now;
}

int pthread_cancel(pthread_t id)
{
    pthr_table_take();
    Thr *t = id == MAIN_ID ? nullptr : pthr_find(id);
    if (!t && id != MAIN_ID) {
        pthr_table_give();
        return ESRCH;
    }
    atomic_store(t ? &t->cancel.pending : &main_cancel.pending, true);
    atomic_store(&pthr_cancel_used, true);
    int core = t ? t->core : 0;
    pthr_table_give();
    if (t == self_thr()) {
        pthread_setcanceltype((t ? &t->cancel : &main_cancel)->type, nullptr);      // 自分: ASYNCHRONOUS ならここで終わる
        return 0;
    }
    pthr_wake();
    if (core == 0)
        cpu_wake_waiters();
    else
        board_ipi_send(core, CANCEL_MBOX_BIT);
    return 0;
}

// 受け付けるようにした・ASYNCHRONOUS にしたとき、もう頼まれていればすぐ終わる
static void async_check(const Cancel *c)
{
    if (c->type == PTHREAD_CANCEL_ASYNCHRONOUS)
        pthr_cancel_point();
}

int pthread_setcancelstate(int state, int *old)
{
    if (state != PTHREAD_CANCEL_ENABLE && state != PTHREAD_CANCEL_DISABLE)
        return EINVAL;
    Cancel none = {0}, *c = cancel_self();
    c = c ? c : &none;
    if (old)
        *old = c->state;
    c->state = state;
    async_check(c);
    return 0;
}

int pthread_setcanceltype(int type, int *old)
{
    if (type != PTHREAD_CANCEL_DEFERRED && type != PTHREAD_CANCEL_ASYNCHRONOUS)
        return EINVAL;
    Cancel none = {0}, *c = cancel_self();
    c = c ? c : &none;
    if (old)
        *old = c->type;
    c->type = type;
    async_check(c);
    return 0;
}

void pthread_testcancel(void)
{
    pthr_cancel_point();
}

int pthread_setname_np(pthread_t id, const char *name)
{
    if (strlen(name) >= 16)
        return ERANGE;
    Thr *t = id == MAIN_ID ? nullptr : pthr_find(id);
    if (id != MAIN_ID && !t)
        return ESRCH;
    if (t)
        strcpy(t->name, name);
    return 0;
}

int pthread_getname_np(pthread_t id, char *name, size_t len)
{
    Thr *t = id == MAIN_ID ? nullptr : pthr_find(id);
    if (id != MAIN_ID && !t)
        return ESRCH;
    const char *n = t ? t->name : "main";
    if (strlen(n) >= len)
        return ERANGE;
    strcpy(name, n);
    return 0;
}

// シグナルは main のスレッド（コア 0）にだけ届く。ほかのスレッドへの pthread_kill は、アプリに届ける
int pthread_kill(pthread_t id, int sig)
{
    if (id != MAIN_ID && !pthr_find(id))
        return ESRCH;
    if (sig == 0)
        return 0;
    return raise(sig) == 0 ? 0 : errno;
}

int pthread_sigmask(int how, const sigset_t *set, sigset_t *old)
{
    return sigprocmask(how, set, old) == 0 ? 0 : errno;
}

int pthread_attr_init(pthread_attr_t *attr)
{
    *attr = (pthread_attr_t){PTHREAD_CREATE_JOINABLE, 8u << 20};
    return 0;
}

int pthread_attr_destroy(pthread_attr_t *)
{
    return 0;
}

int pthread_attr_setdetachstate(pthread_attr_t *attr, int state)
{
    if (state != PTHREAD_CREATE_JOINABLE && state != PTHREAD_CREATE_DETACHED)
        return EINVAL;
    attr->detachstate = state;
    return 0;
}

int pthread_attr_getdetachstate(const pthread_attr_t *attr, int *state)
{
    *state = attr->detachstate;
    return 0;
}

// スタックはコアごとに 8MB（大きさは変えられない。覚えるだけ）
int pthread_attr_setstacksize(pthread_attr_t *attr, size_t size)
{
    attr->stacksize = size;
    return 0;
}

int pthread_attr_getstacksize(const pthread_attr_t *attr, size_t *size)
{
    *size = attr->stacksize ? attr->stacksize : 8u << 20;
    return 0;
}

// ---- once・key ----

int pthread_once(pthread_once_t *once, void (*fn)(void))
{
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit((atomic_int *)(void *)&once->state, &expected, 1,
                                                memory_order_acquire, memory_order_relaxed)) {
        fn();
        atomic_store_explicit((atomic_int *)(void *)&once->state, 2, memory_order_release);
        pthr_wake();
        return 0;
    }
    for (;;) {
        unsigned mark = pthr_wake_mark();
        if (atomic_load_explicit((atomic_int *)(void *)&once->state, memory_order_acquire) == 2)
            break;
        pthr_wait_change(mark);
    }
    return 0;
}

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    pthr_table_take();
    for (unsigned k = 0; k < PTHREAD_KEYS_MAX; k++) {
        if (!pthr_keys[k].used) {
            pthr_keys[k].used = true;
            pthr_keys[k].level = svc_owner() > 0 ? 0 : app_depth();
            pthr_keys[k].destructor = destructor;
            main_keys[k] = nullptr;
            for (int i = 0; i < MAX_THREADS; i++)
                thr[i].keys[k] = nullptr;
            pthr_table_give();
            *key = k;
            return 0;
        }
    }
    pthr_table_give();
    return EAGAIN;
}

int pthread_key_delete(pthread_key_t key)
{
    if (key >= PTHREAD_KEYS_MAX || !pthr_keys[key].used)
        return EINVAL;
    pthr_keys[key].used = false;
    return 0;
}

static void **key_slot(pthread_key_t key)
{
    if (key >= PTHREAD_KEYS_MAX || !pthr_keys[key].used)
        return nullptr;
    Thr *t = self_thr();
    return t ? &t->keys[key] : &main_keys[key];
}

void *pthread_getspecific(pthread_key_t key)
{
    void **s = key_slot(key);
    return s ? *s : nullptr;
}

int pthread_setspecific(pthread_key_t key, const void *value)
{
    void **s = key_slot(key);
    if (!s)
        return EINVAL;
    *s = (void *)value;
    return 0;
}

int sched_yield(void)
{
    sched_yield_now();      // 同じコアにほかのスレッドがあれば交代する
    cpu_relax();
    return 0;
}

// ---- アプリの出入り（os/slimcc/run.c）----

void pthread_app_begin(PthreadApp *outer)
{
    *outer = (PthreadApp){pthr_main_policy, pthr_main_prio, main_cleanup, main_cancel.state, main_cancel.type,
                          atomic_load(&main_cancel.pending)};
    main_cancel = (Cancel){0};
    pthr_main_policy = SCHED_OTHER;
    pthr_main_prio = 0;
    main_cleanup = nullptr;
}

// 終わったアプリ（入れ子の深さ level）と、その中のアプリのスレッドの記録・キーを消す（コアは app_call が
// smp_abort_level で止めてある）
void pthread_app_end(const PthreadApp *outer, int level)
{
    sched_reap();   // 終わったスレッドのスタックを、アプリのヒープを捨てる前に返す
    pthr_table_take();
    for (int i = 0; i < MAX_THREADS; i++)
        if (thr[i].state != T_FREE && thr[i].level >= level)
            thr[i].state = T_FREE;
    for (int k = 0; k < PTHREAD_KEYS_MAX; k++)
        if (pthr_keys[k].level >= level)
            pthr_keys[k].used = false;
    pthr_table_give();
    pthr_main_policy = outer->policy;
    pthr_main_prio = outer->prio;
    main_cleanup = outer->cleanup;
    main_cancel.state = outer->cancel_state;
    main_cancel.type = outer->cancel_type;
    atomic_store(&main_cancel.pending, outer->cancel_pending);
    if (level <= 2)     // いちばん外側のアプリ（シェルが 1）: 調べるのをやめる
        atomic_store(&pthr_cancel_used, false);
}
