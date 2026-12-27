// MicroPython（ports/unix）のスレッドの、Monocs の版。tools/port/micropython.sh が ports/unix/mpthreadport.c の代わりに置く
//
// 元の版は、ゴミ集めのとき、ほかのスレッドにシグナルを送って、そのスレッド自身にレジスタとスタックを調べさせる。
// Monocs のシグナルは main にしか届かないので、CPython と同じく GIL（1 度に 1 つのスレッドだけが Python を動かす）を
// 使い、GIL を放すときに、そのスレッドのレジスタとスタックの位置を控えておく。ゴミ集めをするスレッドは GIL を持って
// いるので、ほかのスレッドは必ず「放したところ」か、その先の待つ関数の中にいて、控えた所から上だけを見ればよい
//
// もう 1 つの違い: Monocs のシグナルの関数（Ctrl-C）は、main が何かを待つところでだけ呼ばれる。計算し続ける
// プログラムも止められるように、GIL を取り直すときに受け取る

#include <errno.h>
#include <setjmp.h>
#include <semaphore.h>
#include <signal.h>
#include <stdlib.h>

#include "py/runtime.h"
#include "py/mpthread.h"
#include "py/gc.h"
#include "py/mphal.h"
#include "stack_size.h"
#if MICROPY_MONOCS_HW
#include "shared/runtime/softtimer.h"
#endif

#if MICROPY_PY_THREAD

#define THREAD_STACK_OVERFLOW_MARGIN (8192)
#define FRAME_WORDS 64

typedef struct _mp_thread_t {
    pthread_t id;
    int ready;                      // GIL を取って動き始めた
    void *arg;                      // 始めの引数（ゴミ集めの根）
    // GIL を放したときの控え
    void **sp, **top;               // スタックの位置と、上の端
    jmp_buf regs;                   // レジスタ
    void *frame[FRAME_WORDS];       // gil_give までの関数が、呼んだ側のレジスタを退避した所（戻ると上書きされる）
    struct _mp_thread_t *next;
} mp_thread_t;

static mp_thread_recursive_mutex_t thread_mutex;    // スレッドの並びなど
static mp_thread_t *thread;
static pthread_t main_id;
static _Thread_local mp_thread_t *self;
static _Thread_local mp_state_thread_t *state;

// ---- GIL: 待っているスレッドがいれば、放すときに、いちばん長く待っているものに渡す（放してすぐ取り直すループでも、
// ほかのスレッドが必ず動ける） ----

typedef struct waiter {
    sem_t sem;
    struct waiter *next;
} waiter_t;

static pthread_mutex_t gil_lock = PTHREAD_MUTEX_INITIALIZER;
static waiter_t *gil_first, *gil_last;
static int gil_held;
static int stopping;            // main が終わるところ: GIL を放さない

static void gil_wait(void) {
    pthread_mutex_lock(&gil_lock);
    if (!gil_held) {
        gil_held = 1;
        pthread_mutex_unlock(&gil_lock);
        return;
    }
    waiter_t w;
    sem_init(&w.sem, 0, 0);
    w.next = NULL;
    if (gil_last) {
        gil_last->next = &w;
    } else {
        gil_first = &w;
    }
    gil_last = &w;
    pthread_mutex_unlock(&gil_lock);
    while (sem_wait(&w.sem) != 0) {
    }
}

bool monocs_is_main_thread(void) {
    return self && self->id == main_id;
}

static void gil_take(void) {
    gil_wait();
    if (monocs_is_main_thread()) {
        sigset_t none;                          // 届いているシグナルの関数を呼ぶ（何も変えない）
        sigemptyset(&none);
        sigprocmask(SIG_BLOCK, &none, NULL);
        #if MICROPY_MONOCS_HW
        monocs_events_poll();                   // Pin.irq・Timer
        #endif
    }
}

static MP_NOINLINE void gil_give(void) {
    if (stopping) {
        return;
    }
    if (self && thread->next) {     // 1 本だけのときは要らない（スレッドを作れるのは、GIL を持つスレッドだけ）
        void **sp;
        __asm__ volatile ("mov %0, sp" : "=r" (sp));
        setjmp(self->regs);
        self->sp = sp;
        self->top = (void **)MP_STATE_THREAD(stack_top);
        for (size_t i = 0; i < FRAME_WORDS && sp + i < self->top; i++) {
            self->frame[i] = sp[i];
        }
    }
    pthread_mutex_lock(&gil_lock);
    waiter_t *w = gil_first;
    if (w) {
        gil_first = w->next;
        if (!gil_first) {
            gil_last = NULL;
        }
    } else {
        gil_held = 0;
    }
    pthread_mutex_unlock(&gil_lock);
    if (w) {
        sem_post(&w->sem);
    }
}

// ---- スレッド ----

void mp_thread_unix_begin_atomic_section(void) {
    mp_thread_recursive_mutex_lock(&thread_mutex, true);
}

void mp_thread_unix_end_atomic_section(void) {
    mp_thread_recursive_mutex_unlock(&thread_mutex);
}

void mp_thread_init(void) {
    state = &mp_state_ctx.thread;
    mp_thread_recursive_mutex_init(&thread_mutex);
    thread = calloc(1, sizeof(mp_thread_t));
    thread->id = pthread_self();
    thread->ready = 1;
    self = thread;
    main_id = thread->id;
}

// 終わり: main は GIL を持ったまま戻るので、ほかのスレッドはもう Python を動かさない（アプリが終わると OS が止める）
void mp_thread_deinit(void) {
    stopping = 1;
}

void mp_thread_gc_others(void) {
    #if MICROPY_MONOCS_HW
    soft_timer_gc_mark_all();       // 動いている machine.Timer
    #endif
    mp_thread_unix_begin_atomic_section();
    for (mp_thread_t *th = thread; th != NULL; th = th->next) {
        gc_collect_root(&th->arg, 1);
        if (th == self || !th->ready || !th->sp) {
            continue;
        }
        gc_collect_root((void **)(void *)&th->regs, sizeof(th->regs) / (sizeof(void *)));
        gc_collect_root(th->frame, FRAME_WORDS);
        gc_collect_root(th->sp, th->top - th->sp);
    }
    mp_thread_unix_end_atomic_section();
}

mp_state_thread_t *mp_thread_get_state(void) {
    return state;
}

void mp_thread_set_state(mp_state_thread_t *s) {
    state = s;
}

mp_uint_t mp_thread_get_id(void) {
    return (mp_uint_t)pthread_self();
}

typedef struct {
    void *(*entry)(void *);
    void *arg;
    mp_thread_t *th;
} start_t;

static void *start_thread(void *p) {
    start_t s = *(start_t *)p;
    free(p);
    self = s.th;
    self->id = pthread_self();
    return s.entry(s.arg);
}

// GIL を取った後に、modthread.c の thread_entry から
void mp_thread_start(void) {
    self->ready = 1;
}

mp_uint_t mp_thread_create(void *(*entry)(void *), void *arg, size_t *stack_size) {
    if (*stack_size == 0) {
        *stack_size = 32768 * UNIX_STACK_MULTIPLIER;
    }
    if (*stack_size < (size_t)PTHREAD_STACK_MIN) {
        *stack_size = (size_t)PTHREAD_STACK_MIN;
    }

    mp_thread_t *th = calloc(1, sizeof(mp_thread_t));
    start_t *s = malloc(sizeof(start_t));
    if (!th || !s) {
        free(th);
        free(s);
        mp_raise_OSError(ENOMEM);
    }
    th->arg = arg;
    *s = (start_t) {entry, arg, th};

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, *stack_size);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);

    mp_thread_unix_begin_atomic_section();
    th->next = thread;
    thread = th;
    pthread_t id;
    int ret = pthread_create(&id, &attr, start_thread, s);
    if (ret != 0) {
        thread = th->next;
    }
    mp_thread_unix_end_atomic_section();
    if (ret != 0) {
        free(th);
        free(s);
        mp_raise_OSError(ret);
    }
    *stack_size -= THREAD_STACK_OVERFLOW_MARGIN;    // 使い切ったことに気づいてから戻る分
    return (mp_uint_t)id;
}

void mp_thread_finish(void) {
    mp_thread_unix_begin_atomic_section();
    for (mp_thread_t **p = &thread; *p != NULL; p = &(*p)->next) {
        if (*p == self) {
            *p = self->next;
            break;
        }
    }
    mp_thread_unix_end_atomic_section();
    free(self);
    self = NULL;
}

// ---- mutex ----

void mp_thread_mutex_init(mp_thread_mutex_t *mutex) {
    pthread_mutex_init(mutex, NULL);
}

int mp_thread_mutex_lock(mp_thread_mutex_t *mutex, int wait) {
    if (mutex == &MP_STATE_VM(gil_mutex)) {
        gil_take();
        return 1;
    }
    int ret = wait ? pthread_mutex_lock(mutex) : pthread_mutex_trylock(mutex);
    return ret == 0 ? 1 : ret == EBUSY ? 0 : -ret;
}

void mp_thread_mutex_unlock(mp_thread_mutex_t *mutex) {
    if (mutex == &MP_STATE_VM(gil_mutex)) {
        gil_give();
    } else {
        pthread_mutex_unlock(mutex);
    }
}

void mp_thread_recursive_mutex_init(mp_thread_recursive_mutex_t *mutex) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(mutex, &attr);
    pthread_mutexattr_destroy(&attr);
}

int mp_thread_recursive_mutex_lock(mp_thread_recursive_mutex_t *mutex, int wait) {
    return mp_thread_mutex_lock(mutex, wait);
}

void mp_thread_recursive_mutex_unlock(mp_thread_recursive_mutex_t *mutex) {
    mp_thread_mutex_unlock(mutex);
}

#endif // MICROPY_PY_THREAD
