// コア間のロック（lock.h）と、picolibc のロックの関数
// 出典: picolibc libc/misc/lock.c（__retarget_lock_* の仕様。静的なロックは __lock___libc_recursive_mutex だけ）
//
// picolibc は single-thread=false でビルドし、malloc・atexit・環境変数などは 1 つの再帰ロック
// （__libc_recursive_mutex）、ファイル（fopen した FILE）はファイルごとのロックで守る。
// コンソール（stdin・stdout・stderr）にはロックがないので、コアの出力は文字の単位で混ざりうる。
// Cortex-A53 には LSE がないので、ldaxr/stxr（C11 のアトミック。-mno-outline-atomics）で取る。

#include "svc.h"
#include <sys/lock.h>
#include "waitprof.h"
#include "lock.h"
#include "smp.h"
#include "uart.h"
#include "cpu.h"

struct __lock __lock___libc_recursive_mutex = { KLOCK_INIT };

// __retarget_lock_init で配るロック（FILE ごと）。ヒープから取らないのは、
// malloc のロックの中から呼ばれることがあり、後始末で全部をたどる必要があるため
#define POOL_SIZE LOCK_POOL_SIZE
static struct __lock pool[POOL_SIZE];
// 0 = 空き、P_BUSY = 配る・返す途中、P_USED = 使っている。ロックの中身は、いちど使い始めたら配るときに書き直さない:
// lock_pool_each がほかのコアでちょうど取っていると、書き直されたロックを外せず、そのコアの depth が 1 つ残る
// （depth が残ると中断が届かず、アプリの終わりに 60 秒待つ。2026-12-24 に作って、リークの試験で見つけた）
enum { P_FREE, P_BUSY, P_USED };
static atomic_int pool_state[POOL_SIZE];
static bool pool_begun[POOL_SIZE];
static _LOCK_T *pool_where[POOL_SIZE];  // 配った先（FILE の中のポインタ）の番地。lock_pool_forget が見る
static bool pool_file[POOL_SIZE];       // fopen・fdopen したファイルのもの（lock_pool_mark）

// 使い切ったときに共用するロック。ライブラリ全体のロック（malloc も使う）と分ける: 前は同じもので、FILE の書き出しが
// 「FILE（= malloc）→ VFS」、open などが「VFS → malloc」の順に取り、コアどうしが待ち合って止まった（2026-12-23）
static struct __lock pool_shared = { KLOCK_INIT };

// コアごとの「持っている OS のロックの数」。ロックを取るたび・外すたびに、そのコアが書く。
// コアごとに別のキャッシュラインに置く（4 つの int を並べると、3 コアが同じラインを奪い合った）
static struct {
    alignas(CACHE_LINE) volatile int n;
    volatile int deferred;      // n のうち、ロックではなく中断を後回しにしているだけの分（abort_defer_begin）
} depth_of[SMP_MAX_CORES];
#define depth(core) (depth_of[core].n)

// サービスのコア（コア 3）が OS のロックを待つ・持っていた時間は、サービスの見張り（os/kernel/svc.c）の時計から
// 外す。SD カードへの書き出しのような重い仕事は、どれだけ長くても止めない（2026-12-04。sftp の書き込みで
// sshd の 1 回の poll が 3.7 秒になった）。サービスのコアのときだけ測る（コア 0〜2 のロックの速さは変えない）
// 待っている間も（depth はまだ 0）、見張りは数えない（svc_lock_busy。2026-12-11: コア 0 が SD カードへの書き出しで
// VFS のロックを 5 秒以上持ち、それを待っていた sshd が止められた）
static uint64_t svc_lock_since;
static volatile bool svc_in_lock;

static inline void svc_lock_enter(int me)
{
    if (me == SVC_CORE && depth(me) == 0) {
        svc_lock_since = cpu_counter();
        svc_in_lock = true;
    }
}

static inline void svc_lock_leave(int me)
{
    if (me == SVC_CORE) {
        svc_guard_exclude(cpu_counter() - svc_lock_since);
        svc_in_lock = false;
    }
}

// サービスのコアが OS のロックを待っている・持っている（svc.c の見張りが数えない）
bool svc_lock_busy(void)
{
    return svc_in_lock || depth(SVC_CORE) > 0;
}

// サービスの関数を途中で止めたとき（svc.c。ロックはその前に外してある）
void svc_lock_forget(void)
{
    svc_in_lock = false;
}

// defer: 持っている間、そのコアの中断を後回しにする（OS・C ライブラリのロック）。
// depth は取れたときに増やす（待っている間は中断できるように。待つ間も後回しにすると、ほかのコアが
// 取り直し続けたときに Ctrl-C が効かなくなる）。取ってから depth を増やすまでは割り込みを止める
static void take(struct klock *l, bool defer)
{
    int me = cpu_id();
    if (l->owner == me) {
        l->count++;
        if (defer)
            depth(me)++;
        return;
    }
    if (defer)
        svc_lock_enter(me);     // 待つ時間も外す
    SpinWait w = {0};
    uint64_t t0 = 0;                // ふさがっていたら、待ち始めた時刻（perf wait）
    for (;;) {
        uint64_t daif = cpu_irq_save();
        if (!atomic_exchange_explicit(&l->word, 1, memory_order_acquire)) {
            l->owner = me;
            l->count = 1;
            if (defer)
                depth(me)++;
            cpu_irq_restore(daif);
            if (t0)
                waitprof_note(WAIT_LOCK, l, t0, cpu_counter());
            return;
        }
        cpu_irq_restore(daif);
        if (!t0)
            t0 = cpu_counter();
        while (atomic_load_explicit(&l->word, memory_order_relaxed))
            cpu_relax_wait(&w);
    }
}

static void give(struct klock *l, bool defer)
{
    int me = cpu_id();
    if (l->owner != me || l->count <= 0) {
        uart_puts("\n*** lock: release by a core that does not own the lock\n");
        return;
    }
    if (--l->count == 0) {
        l->owner = -1;
        atomic_store_explicit(&l->word, 0, memory_order_release);
    }
    if (!defer)
        return;
    // 外してから depth を減らす（その間に割り込みが来ても、中断は後回しになるだけ）。
    // 後回しにしていた中断（コア 1〜3）。コア 0 の Ctrl-C は次のタイマー割り込みで止まる
    if (depth(me) == 1)
        svc_lock_leave(me);
    if (--depth(me) == 0 && me != 0)
        smp_check_abort();
}

void abort_defer_begin(void)
{
    int me = cpu_id();
    svc_lock_enter(me);
    depth(me)++;
    depth_of[me].deferred++;
}

void abort_defer_end(void)
{
    int me = cpu_id();
    if (depth(me) == 1)
        svc_lock_leave(me);
    if (depth_of[me].deferred > 0)
        depth_of[me].deferred--;
    if (depth(me) > 0 && --depth(me) == 0 && me != 0)
        smp_check_abort(); // 後回しにしていた中断（コア 0 の Ctrl-C は次のタイマー割り込みで止まる）
}

// 表示に出す名前（perf wait）
const char *lock_name(const struct klock *l)
{
    return l == &vfs_lock ? "vfs (SD card)" : l == &vfs_fc_lock ? "file cache" : l == &wb_lock ? "write-back" : l == &sd_lock ? "SD card" :
           l == &__lock___libc_recursive_mutex.k ? "malloc" :
           (uintptr_t)l >= (uintptr_t)pool && (uintptr_t)l < (uintptr_t)(pool + LOCK_POOL_SIZE) ? "FILE" : "other";
}

void klock_acquire(struct klock *l) { take(l, true); }
void klock_release(struct klock *l) { give(l, true); }

bool klock_try(struct klock *l)
{
    if (l->owner != cpu_id() && atomic_load_explicit(&l->word, memory_order_relaxed))
        return false;
    int me = cpu_id();
    if (l->owner == me) {
        take(l, true);
        return true;
    }
    svc_lock_enter(me);
    uint64_t daif = cpu_irq_save();
    bool got = !atomic_exchange_explicit(&l->word, 1, memory_order_acquire);
    if (got) {
        l->owner = me;
        l->count = 1;
        depth(me)++;
    }
    cpu_irq_restore(daif);
    if (!got && depth(me) == 0)
        svc_lock_leave(me);
    return got;
}

// アプリ用（monocs_mutex_lock）。中断は後回しにしない（外し忘れても Ctrl-C で止められるように）。
// 中断で持ったまま止まっても、ロックはアプリの領域にあり、アプリと一緒に捨てられる
void app_mutex_lock(struct klock *l) { take(l, false); }
void app_mutex_unlock(struct klock *l) { give(l, false); }

int lock_depth(int core)
{
    return depth(core);
}

bool lock_held(void)
{
    int me = cpu_id();
    return depth(me) > depth_of[me].deferred;
}

static void force_release(struct klock *l, int core)
{
    if (l->owner != core)
        return;
    l->count = 0;
    l->owner = -1;
    atomic_store_explicit(&l->word, 0, memory_order_release);
}

void lock_release_all(int core)
{
    if (depth(core) == 0)
        return;
    force_release(&__lock___libc_recursive_mutex.k, core);
    force_release(&vfs_lock, core);
    force_release(&vfs_fc_lock, core);
    force_release(&wb_lock, core);
    force_release(&sd_lock, core);
    force_release(&pool_shared.k, core);
    for (int i = 0; i < POOL_SIZE; i++)
        force_release(&pool[i].k, core);
    depth(core) = 0;
    depth_of[core].deferred = 0;
}

// picolibc のロックの関数（sys/lock.h）。すべて再帰できるロックにする
void __retarget_lock_init(_LOCK_T *lock)
{
    for (int i = 0; i < POOL_SIZE; i++) {
        int expected = P_FREE;
        if (atomic_compare_exchange_strong(&pool_state[i], &expected, P_BUSY)) {
            if (!pool_begun[i])
                pool[i].k = (struct klock)KLOCK_INIT;
            pool_begun[i] = true;
            pool_where[i] = lock;
            pool_file[i] = false;
            *lock = &pool[i];
            atomic_store(&pool_state[i], P_USED);
            return;
        }
    }
    *lock = &pool_shared;   // 使い切ったら共用する（遅くなるが正しく動く）
}

// lo〜hi のメモリを捨てる: その中の FILE に配ったロックを返す（fclose しないで終わったアプリの分。malloc_app_discard）
void lock_pool_forget(const void *lo, const void *hi)
{
    for (int i = 0; i < POOL_SIZE; i++) {
        const void *w = pool_where[i];
        if (atomic_load(&pool_state[i]) == P_USED && w >= lo && w < hi) {
            pool_where[i] = nullptr;
            pool[i].k = (struct klock)KLOCK_INIT;       // 持ったまま止められたもの（使っていたコアはもう止まっている）
            atomic_store(&pool_state[i], P_FREE);
        }
    }
}

// 取れたときだけ true（待たない）
static bool try_take(struct klock *l)
{
    if (l->owner != cpu_id() && atomic_load_explicit(&l->word, memory_order_relaxed))
        return false;
    take(l, true);      // 見た直後にほかのコアが取っても、待つのはわずかな間だけ
    return true;
}

void lock_pool_mark(_LOCK_T lock)
{
    if (lock >= pool && lock < pool + POOL_SIZE)
        pool_file[lock - pool] = true;
}

// lock_pool_mark した FILE のうち、今だれもロックを持っていないものを取って、fn（ロックを置いた FILE の中の番地）を呼ぶ（開いている
// FILE をたどる。os/libc/posix.c の flush_files）。fn の間に FILE は閉じられない（閉じるほうがロックを待つ）
void lock_pool_each(void (*fn)(_LOCK_T *where))
{
    for (int i = 0; i < POOL_SIZE; i++) {
        if (atomic_load(&pool_state[i]) != P_USED || !try_take(&pool[i].k))
            continue;
        _LOCK_T *w = pool_where[i];
        if (atomic_load(&pool_state[i]) == P_USED && pool_file[i] && w)
            fn(w);
        give(&pool[i].k, true);
    }
}

int lock_pool_used(void)
{
    int n = 0;
    for (int i = 0; i < POOL_SIZE; i++)
        n += atomic_load(&pool_state[i]) != P_FREE;
    return n;
}

void __retarget_lock_init_recursive(_LOCK_T *lock)
{
    __retarget_lock_init(lock);
}

void __retarget_lock_close(_LOCK_T lock)
{
    if (lock >= pool && lock < pool + POOL_SIZE) {
        take(&lock->k, true);       // lock_pool_each が書き出している途中なら、終わるまで待つ
        pool_where[lock - pool] = nullptr;
        atomic_store(&pool_state[lock - pool], P_BUSY);
        give(&lock->k, true);
        atomic_store(&pool_state[lock - pool], P_FREE);     // 外してから配れるように
    }
}

void __retarget_lock_close_recursive(_LOCK_T lock)
{
    __retarget_lock_close(lock);
}

void __retarget_lock_acquire(_LOCK_T lock)
{
    klock_acquire(&lock->k);
}

void __retarget_lock_acquire_recursive(_LOCK_T lock)
{
    klock_acquire(&lock->k);
}

void __retarget_lock_release(_LOCK_T lock)
{
    klock_release(&lock->k);
}

void __retarget_lock_release_recursive(_LOCK_T lock)
{
    klock_release(&lock->k);
}
