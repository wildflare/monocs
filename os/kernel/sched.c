// コア 1〜3 の上で、アプリのスレッド（pthread）を交代で動かす（2026-12-04。ユーザーと合意:「スレッドの数がコアの
// 数で決まるのは、同じ C のコードがハードウェアで動いたり動かなかったりする」ので、コアより多くても作れるように。
// main のコア（コア 0）とサービスのコア（コア 3）には手を入れない）。
//
// - 空いたコアがあれば、今までと同じく 1 本に 1 コア（コアのスタックで動き、交代しない。速さは変わらない）
// - 空いたコアがなければ、スレッドの少ないコアに足す。足されたスレッドは、ヒープに取ったスタックと TLS で動く
// - 同じコアに 2 本以上あるときだけ、そのコアのタイマー（CNTP。10ms）を入れ、時間で交代する。待つところ
//   （cpu_wait・pthread の待ち・sleep）でもすぐ交代し、全員が待っていれば眠る（sched_yield_wait）
// - OS のロックを持っている間（lock_depth）と、短いスピンロックの間（sched_nopreempt_begin）は交代しない
// - 切り替えるもの: 呼ばれた側が残すレジスタ・sp・FPCR・TLS（TPIDR_EL0）・スタックのあふれの基準（TPIDR_EL1）。
//   時間で交代するときは、割り込みの入口がすべてのレジスタをスタックに残している（vectors.S）
// - アプリの終わり・スレッドの例外で仕事を止めたら（smp.c の abort_return）、このコアのスレッドはすべて捨てる
//   （足したスレッドのスタックはアプリのヒープなので、アプリと一緒に捨てられる）
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "sched.h"
#include "smp.h"
#include "lock.h"
#include "sysreg.h"
#include "tls.h"
#include "apptls.h"
#include "mmu.h"
#include "exception.h"
#include "../drivers/bcm2837.h"
#include "../drivers/mmio.h"

#define SLICE_HZ        100         // 時間で交代する間隔（10ms）
#define REDZONE         (72 * 1024) // スタックの下の余り（vectors.S のスタックのあふれの確かめ: 基準から 72KB）

void sched_thread_entry(void);      // sched_switch.S

static struct {
    alignas(CACHE_LINE) atomic_flag lock;
    SchedThread host;       // コアのスタックで動く最初のスレッド
    SchedThread *cur;       // 今動いているもの
    int n;                  // 輪の中のスレッド（host を含む）
    int idle_round;         // 続けて「待っているので交代」した回数（n に届いたら眠る）
    bool active;            // スレッドの仕事が動いている
    int nopreempt;
    uint64_t core_tp, core_el1;     // コアの TLS とスタックの基準（捨てるときに戻す）
} rq[SMP_MAX_CORES];

static atomic_flag zlock;
static void *zombies[256];          // 終わったスレッドのスタック（ふつうの文脈で返す）
static int nzombies;

static inline uint64_t irq_save(void)
{
    uint64_t d = read_sysreg(daif);
    __asm__ volatile("msr daifset, #2" ::: "memory");
    return d;
}

static inline void irq_restore(uint64_t d)
{
    __asm__ volatile("msr daif, %0" ::"r"(d) : "memory");
}

static void take(atomic_flag *l)
{
    while (atomic_flag_test_and_set_explicit(l, memory_order_acquire))
        __asm__ volatile("yield");
}

static void give(atomic_flag *l)
{
    atomic_flag_clear_explicit(l, memory_order_release);
}

// このコアのタイマー（CNTP）。2 本以上のときだけ入れる
static void timer_set(bool on)
{
    if (on) {
        uint64_t f = read_sysreg(cntfrq_el0);
        write_sysreg(cntp_cval_el0, read_sysreg(cntpct_el0) + f / SLICE_HZ);
        write_sysreg(cntp_ctl_el0, 1);
    } else {
        write_sysreg(cntp_ctl_el0, 0);
    }
    isb();
}

static void kick(int core)
{
    if (core == cpu_id())
        timer_set(rq[core].n >= 2);
    else
        mmio_write32(CORE0_MBOX0_SET + 16 * core, SCHED_MBOX_BIT);
}

// ---- 最初のスレッド（コアのスタック）----

static void host_main(void *p)
{
    (void)p;
    int core = cpu_id();
    SchedThread *h = &rq[core].host;
    rq[core].core_tp = read_sysreg(tpidr_el0);
    rq[core].core_el1 = read_sysreg(tpidr_el1);
    h->ctx.tpidr_el0 = rq[core].core_tp;
    h->ctx.tpidr_el1 = rq[core].core_el1;
    h->fn(h->arg);
    // 自分は終わった。足されたスレッドが残っていれば、それが終わるまで（眠りながら）交代し続ける
    uint64_t d = irq_save();
    take(&rq[core].lock);
    h->host_done = true;
    while (rq[core].n > 1) {
        give(&rq[core].lock);
        irq_restore(d);
        if (!sched_yield_wait()) {
            uint64_t t0 = read_sysreg(cntpct_el0);
            __asm__ volatile("sevl\n\twfe\n\twfe" ::: "memory");
            smp_add_idle(core, read_sysreg(cntpct_el0) - t0);
        }
        d = irq_save();
        take(&rq[core].lock);
    }
    rq[core].active = false;
    rq[core].n = 0;
    rq[core].cur = nullptr;
    give(&rq[core].lock);
    timer_set(false);
    irq_restore(d);
}

bool sched_start_host(int core, void (*fn)(void *), void *arg)
{
    if (core < 1 || core >= SMP_MAX_CORES)
        return false;
    uint64_t d = irq_save();
    take(&rq[core].lock);
    if (rq[core].active || smp_busy(core)) {
        give(&rq[core].lock);
        irq_restore(d);
        return false;
    }
    SchedThread *h = &rq[core].host;
    memset(h, 0, sizeof *h);
    h->fn = fn;
    h->arg = arg;
    h->host = true;
    h->core = core;
    h->next = h;
    rq[core].cur = h;
    rq[core].n = 1;
    rq[core].idle_round = 0;
    rq[core].nopreempt = 0;
    rq[core].active = true;
    bool ok = smp_run_thread(core, host_main, nullptr);
    if (!ok) {
        rq[core].active = false;
        rq[core].n = 0;
        rq[core].cur = nullptr;
    }
    give(&rq[core].lock);
    irq_restore(d);
    return ok;
}

// ---- 足したスレッド（ヒープのスタック）----

[[noreturn]] void sched_thread_main(SchedThread *t)
{
    __asm__ volatile("msr daifclr, #2" ::: "memory");   // 割り込みを受ける（時間で交代、中断の知らせ）
    t->fn(t->arg);
    // 終わり: 輪から外して次へ（戻らない）。スタックは、次に動くもののふつうの文脈で返す（sched_reap）
    int core = t->core;
    irq_save();
    take(&rq[core].lock);
    SchedThread *p = t;
    while (p->next != t)
        p = p->next;
    p->next = t->next;
    rq[core].n--;
    SchedThread *nx = t->next;
    rq[core].cur = nx;
    rq[core].idle_round = 0;
    give(&rq[core].lock);
    take(&zlock);
    if (nzombies < (int)(sizeof zombies / sizeof zombies[0]))
        zombies[nzombies++] = t->mem;   // いっぱいなら、アプリの終わりにヒープごと捨てられる
    give(&zlock);
    if (rq[core].n < 2)
        timer_set(false);
    struct sched_ctx dead;
    sched_switch(&dead, &nx->ctx);
    __builtin_unreachable();
}

bool sched_add(int core, void (*fn)(void *), void *arg, size_t stack)
{
    if (core < 1 || core >= SMP_MAX_CORES)
        return false;
    const AppTls *at = apptls_cur;      // 作ったスレッドのアプリの TLS の変数も、新しいスレッドに（os/kernel/apptls.c）
    size_t tls = tls_block_size();
    if (at && at->off + at->size > tls)
        tls = at->off + at->size;
    stack = (stack + REDZONE + 15) & ~(size_t)15;
    size_t head = (sizeof(SchedThread) + 63) & ~(size_t)63;
    char *mem = malloc(head + tls + 64 + stack);
    if (!mem)
        return false;
    SchedThread *t = (SchedThread *)mem;
    memset(t, 0, sizeof *t);
    t->fn = fn;
    t->arg = arg;
    t->core = core;
    t->mem = mem;
    char *tlsmem = (char *)(((uintptr_t)mem + head + 63) & ~(uintptr_t)63);
    char *sbase = (char *)(((uintptr_t)tlsmem + tls + 15) & ~(uintptr_t)15);
    t->ctx.tpidr_el0 = (uint64_t)tls_init_block(tlsmem, core);
    apptls_setup_block((char *)t->ctx.tpidr_el0, at);
    t->ctx.tpidr_el1 = (uint64_t)sbase;
    t->ctx.sp = ((uint64_t)sbase + stack) & ~(uint64_t)15;
    t->ctx.x19_x30[0] = (uint64_t)t;
    t->ctx.x19_x30[11] = (uint64_t)sched_thread_entry;
    t->ctx.fpcr = 0;
    uint64_t d = irq_save();
    take(&rq[core].lock);
    if (!rq[core].active || (rq[core].host.host_done && rq[core].n <= 1)) {
        give(&rq[core].lock);
        irq_restore(d);
        free(mem);
        return false;
    }
    SchedThread *c = rq[core].cur;
    t->next = c->next;
    c->next = t;
    rq[core].n++;
    rq[core].idle_round = 0;
    give(&rq[core].lock);
    irq_restore(d);
    __asm__ volatile("dsb ish\n\tsev" ::: "memory");
    kick(core);
    return true;
}

int sched_count(int core)
{
    if (core < 1 || core >= SMP_MAX_CORES || !rq[core].active)
        return 0;
    int n = rq[core].n;
    return rq[core].host.host_done ? n - 1 : n;
}

void *sched_self(void)
{
    int core = cpu_id();
    if (core == 0 || !rq[core].active || !rq[core].cur)
        return nullptr;
    SchedThread *c = rq[core].cur;
    return c->host && c->host_done ? nullptr : c->arg;
}

// ---- 交代 ----

// 割り込みを止めて、ロックの外で: 次へ切り替える（戻ってきたら、このスレッドの番）
static void switch_next(int core)
{
    take(&rq[core].lock);
    SchedThread *prev = rq[core].cur, *nx = prev ? prev->next : nullptr;
    if (!nx || nx == prev) {
        give(&rq[core].lock);
        return;
    }
    rq[core].cur = nx;
    give(&rq[core].lock);
    sched_switch(&prev->ctx, &nx->ctx);
}

static bool can_switch(int core)
{
    return core != 0 && rq[core].active && rq[core].n >= 2 && lock_depth(core) == 0 && rq[core].nopreempt == 0;
}

bool sched_yield_wait(void)
{
    int core = cpu_id();
    if (core == 0)
        return false;
    uint64_t d = irq_save();
    if (!can_switch(core)) {
        irq_restore(d);
        return false;
    }
    if (++rq[core].idle_round >= rq[core].n) {
        rq[core].idle_round = 0;    // 全員が待っている: 呼んだ側が眠る（受信・sev・10ms のタイマーで起きる）
        irq_restore(d);
        return false;
    }
    switch_next(core);
    irq_restore(d);
    return true;
}

void sched_yield_now(void)
{
    int core = cpu_id();
    uint64_t d = irq_save();
    if (can_switch(core))
        switch_next(core);
    irq_restore(d);
}

void sched_nopreempt_begin(void)
{
    int core = cpu_id();
    if (core)
        rq[core].nopreempt++;
}

void sched_nopreempt_end(void)
{
    int core = cpu_id();
    if (core && rq[core].nopreempt > 0)
        rq[core].nopreempt--;
}

void sched_handle_irq(int core, bool timer, bool kicked)
{
    if (timer || kicked)
        timer_set(rq[core].active && rq[core].n >= 2);
    if (timer && can_switch(core)) {
        rq[core].idle_round = 0;
        switch_next(core);
    }
}

void sched_core_reset(int core)
{
    if (core < 1 || core >= SMP_MAX_CORES)
        return;
    timer_set(false);
    if (rq[core].core_tp) {
        write_sysreg(tpidr_el0, rq[core].core_tp);
        write_sysreg(tpidr_el1, rq[core].core_el1);
        isb();
    }
    atomic_flag_clear(&rq[core].lock);
    rq[core].active = false;
    rq[core].n = 0;
    rq[core].cur = nullptr;
    rq[core].nopreempt = 0;
}

void sched_reap(void)
{
    for (;;) {
        uint64_t d = irq_save();
        take(&zlock);
        void *m = nzombies ? zombies[--nzombies] : nullptr;
        give(&zlock);
        irq_restore(d);
        if (!m)
            return;
        free(m);
    }
}

void sched_forget(void)
{
    uint64_t d = irq_save();
    take(&zlock);
    nzombies = 0;
    give(&zlock);
    irq_restore(d);
}
