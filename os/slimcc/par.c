// 1 つのファイルを、空いているコアで手分けしてコンパイルする（cc/gen_jobs.c に、コアを貸す。2027-01-01）
//
// 貸せるコアは 2 種類:
//   - run_compile_many（build.c）の仕事が終わって、ほかのコアのファイルを待っているコア（par_help。コア 0 も）。
//   - コア 0 が頼むときだけ、何もしていないコア（smp_is_idle）。アプリが使っているコア・使い終わりを待たれているコアは借りない。
// 頼んだコアと手伝うコアのどれかが例外で止まったら、待っている側が slimcc_par_pause の偽で気づき、残りは頼んだコアが 1 つずつ作る。
// docs/slimcc-compile-speed.md の 15

#include <stdatomic.h>
#include "../kernel/lock.h"
#include "../kernel/smp.h"
#include "../libc/heap.h"
#include "cpu.h"
#include "libslimcc.h"
#include "par.h"
#include "timer.h"

enum { OFF, BUSY, FREE, CLAIMED, HELPING };

static struct {
    alignas(CACHE_LINE) atomic_int state;
    void (*fn)(void *);
    void *arg;
    int owner;              // 頼んだコア
    atomic_bool finished;   // 頼まれた仕事が終わった
    bool direct;            // 何もしていないコアを、smp_run で始めた
    unsigned team;          // 頼んだコア: 手伝っているコアの印
} slot[SMP_MAX_CORES];

// コア c が止まった（例外）か。コア 0 の例外は、ほかのコアの仕事も止める（smp_abort_level）
static bool dead(int c)
{
    return c != 0 && !smp_busy(c);
}

void par_reset(void)
{
    for (int c = 0; c < SMP_MAX_CORES; c++)
        atomic_store(&slot[c].state, OFF);
}

void par_busy(int core, bool busy)
{
    atomic_store(&slot[core].state, busy ? BUSY : OFF);
}

static bool others_busy(int me)
{
    for (int c = 0; c < SMP_MAX_CORES; c++)
        if (c != me && atomic_load(&slot[c].state) == BUSY && !dead(c))
            return true;
    return false;
}

void par_help(void)
{
    int me = cpu_id();
    atomic_store(&slot[me].state, FREE);
    for (;;) {
        int st = atomic_load(&slot[me].state);
        if (st == HELPING) {
            slot[me].fn(slot[me].arg);
            atomic_store(&slot[me].state, FREE);
            atomic_store(&slot[me].finished, true);
            cpu_wake_waiters();
        } else if (st == FREE && !others_busy(me)) {
            if (atomic_compare_exchange_strong(&slot[me].state, &st, OFF))
                break;
        } else {
            cpu_wait();
        }
    }
    cpu_wake_waiters();     // ほかの待っているコアも、もう終わりか見る
}

static void direct_main(void *arg)
{
    int me = (int)(intptr_t)arg;
    malloc_kernel_begin();      // build.c の compile_worker と同じ
    slot[me].fn(slot[me].arg);
    slimcc_release();
    malloc_kernel_end();
    atomic_store(&slot[me].finished, true);
}

static void assign(int c, int me, void (*fn)(void *), void *arg, bool direct)
{
    slot[c].fn = fn;
    slot[c].arg = arg;
    slot[c].owner = me;
    slot[c].direct = direct;
    atomic_store(&slot[c].finished, false);
}

int slimcc_par_start(void (*fn)(void *), void *arg, int max)
{
    int me = cpu_id(), n = 0;
    slot[me].team = 0;
    slot[me].owner = me;
    for (int c = 0; c < SMP_MAX_CORES && n < max; c++) {
        int st = FREE;
        if (c == me || dead(c) || !atomic_compare_exchange_strong(&slot[c].state, &st, CLAIMED))
            continue;
        assign(c, me, fn, arg, false);
        slot[me].team |= 1u << c;
        atomic_store(&slot[c].state, HELPING);
        n++;
    }
    for (int c = 1; c < SMP_MAX_CORES && n < max && me == 0; c++) {
        if (atomic_load(&slot[c].state) != OFF || !smp_is_idle(c))
            continue;
        assign(c, me, fn, arg, true);
        if (!smp_run(c, direct_main, (void *)(intptr_t)c))
            continue;
        slot[me].team |= 1u << c;
        n++;
    }
    if (n)
        cpu_wake_waiters();
    return n;
}

void slimcc_par_wait(void)
{
    int me = cpu_id();
    for (int c = 0; c < SMP_MAX_CORES; c++) {
        if (!(slot[me].team >> c & 1))
            continue;
        if (slot[c].direct)
            smp_wait(c);
        while (!slot[c].direct && !atomic_load(&slot[c].finished) && !dead(c))
            cpu_wait();
    }
    slot[me].team = 0;
}

// ほかのコアの関数ができるのを待つ間（すぐ終わることが多い）。できた知らせ（slimcc_par_wake）の wfe で眠る。調べた後に来た
// 知らせは溜まっているので、寝過ごさない（ほかの sev・割り込みで早く起きてもよい）
bool slimcc_par_pause(void)
{
    uint64_t t0 = cpu_counter();
    cpu_wait_event();
    cpu_idle_account(cpu_counter() - t0);
    int owner = slot[cpu_id()].owner;
    if (dead(owner))
        return false;
    for (int c = 0; c < SMP_MAX_CORES; c++)
        if ((slot[owner].team >> c & 1) && !atomic_load(&slot[c].finished) && dead(c) && !atomic_load(&slot[c].finished))
            return false;
    return true;
}

void slimcc_par_wake(void)
{
    cpu_wake_others();
}
