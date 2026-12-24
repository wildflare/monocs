// ウォッチドッグ（2026-11-20。Wi-Fi だけでつないでいるとき、固まった・止まった実機を電源の入れ直しなしで戻す）
//
//   - 起動したらすぐ入れ、コア 0 のタイマー割り込み（10ms ごと）が餌をやる（watchdog_tick）。割り込みが止まって
//     固まると、餌が来ないので約 16 秒（20 ビットの最大）でリセットされる。
//   - カーネルが止まるとき（例外など）は kernel_halt: 表示を送り切り、記録に終わり方を残して（os/kernel/klog.c。
//     再起動をまたいで残る）、HALT_DELAY_S 秒後に再起動する。
//   - 試しの起動（os/kernel/tryboot.c）の期限を過ぎたら、リセットして前のカーネルに戻る。そこで止まっても戻るよう、餌もやめる（watchdog_starve）。
//   - シェルの `watchdog off` で止められる（固まった様子を UART・デバッガで見たいとき。次の起動でまた入る）。
// ウォッチドッグのレジスタは基板の側（os/board/rpi3/power.c）。
#include <stdatomic.h>
#include <stdio.h>
#include "watchdog.h"
#include "klog.h"
#include "cpu.h"
#include "board.h"
#include "timer.h"
#include "uart.h"
#include "lock.h"
#include "exception.h"
#include "app.h"

#define HALT_DELAY_S    5                   // 止まってから再起動するまで（UART の表示を読む間）

static atomic_bool enabled;
static atomic_bool starved;

void watchdog_init(void)
{
    if (!board_watchdog_usable()) {
        klog_printf("watchdog: not used (not the BCM2837's 19.2 MHz timer; QEMU?)");
        return;
    }
    board_watchdog_start();
    atomic_store(&enabled, true);
}

void watchdog_tick(void)
{
    if (atomic_load(&enabled) && !atomic_load(&starved))
        board_watchdog_feed();
}

void watchdog_starve(void)
{
    atomic_store(&starved, true);
}

void watchdog_set(bool on)
{
    if (on && !board_watchdog_usable())
        return;     // 実機でない（watchdog_init）
    if (on) {
        atomic_store(&starved, false);
        board_watchdog_start();
    } else {
        board_watchdog_stop();
    }
    atomic_store(&enabled, on);
}

bool watchdog_enabled(void)
{
    return atomic_load(&enabled);
}

[[noreturn]] void kernel_halt(const char *why)
{
    cpu_irq_off();
    klog_set_end(KLOG_END_HALT);
    klog_tee_begin();       // 止まるときの表示も記録に（次の起動の /var/log/dmesg.crash で読める）
    uart_puts(why);
    if (atomic_load(&enabled)) {
        uart_puts(", system halted; restarting in ");
        uart_putdec(HALT_DELAY_S);
        uart_puts(" s (watchdog off: stays halted)\n");
    } else {
        uart_puts(", system halted\n");
    }
    klog_tee_end();
    klog_persist_flush();
    uart_flush();   // 止まる前に、送信バッファの表示を送り切る
    if (atomic_load(&enabled)) {
        uint64_t end = timer_now_us() + (uint64_t)HALT_DELAY_S * 1000000;
        while (timer_now_us() < end)
            ;
        board_reset_soon(false);
    }
    for (;;)
        cpu_wait_event();
}

// ---- 固まったときの手がかり（2026-12-19。実機が fd の操作中にときどき固まり、割り込みも止まって記録が残らない件） ----
// spin_note: cpu_relax のたびに呼ばれる。同じ所で 2 秒以上回り続けたら、そのコアが 1 回だけ記録に書く。
// core0_stall_check: サービスのコアから。コア 0 のタイマーが 2 秒進まなければ、コア 0 が最後の割り込みのときに
// いた番地を書く。記録は再起動をまたいで残る（次の起動の /var/log/dmesg.crash）
extern struct klock vfs_lock, vfs_fc_lock;
struct __lock { struct klock k; };
extern struct __lock __lock___libc_recursive_mutex;
int net_lock_owner(void);

static struct {
    alignas(CACHE_LINE) const char *file;
    int line;
    uint64_t start, last;
    bool told;
} spin[4];

static void owners(char *b, int n)
{
    uint64_t pc, lr;
    core0_where(&pc, &lr);
    snprintf(b, n, "net %d, vfs %d, vfs_fc %d, malloc %d; core 0 last irq at pc %#lx lr %#lx; app %s",
                       net_lock_owner(), vfs_lock.owner, vfs_fc_lock.owner, __lock___libc_recursive_mutex.k.owner,
                       (unsigned long)pc, (unsigned long)lr, app_is_running() ? "running" : "none");
}

// コア 0 のタイマーが止まっているとき: FIQ を送り、割り込みを止めたままのコア 0 が今いる番地と呼び出し元を記録に書く
// （2026-12-23）。答えがなければ、CPU そのものが止まっている（周辺機器の読み書きから戻らない、など）
static void probe_core0(void)
{
    static atomic_flag busy = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&busy))
        return;
    Core0Probe p, q;
    core0_probe_get(&p);
    board_probe_core0();
    uint64_t end = cpu_counter() + cpu_counter_hz() / 20;
    do
        core0_probe_get(&q);
    while (q.seq == p.seq && cpu_counter() < end);
    if (q.seq == p.seq) {
        klog_printf("stall: core 0 does not answer the FIQ probe (the CPU itself is stuck?)");
    } else {
        char b[CORE0_PROBE_FRAMES * 12 + 1];
        int n = 0;
        b[0] = '\0';
        for (int i = 0; i < q.n && n < (int)sizeof b; i++)
            n += snprintf(b + n, sizeof b - (size_t)n, " %#lx", (unsigned long)q.from[i]);
        klog_printf("stall: core 0 is at pc %#lx lr %#lx (interrupts %s), called from%s", (unsigned long)q.pc,
                    (unsigned long)q.lr, q.spsr & 0x80 ? "off" : "on", b);
    }
    atomic_flag_clear(&busy);
}

void spin_note(const char *file, int line)
{
    int me = cpu_id();
    if (me < 0 || me > 3)
        return;
    uint64_t now = cpu_counter();
    // 差は符号つきで比べる: now を読んだ後に割り込みの中でも呼ばれると、start・last のほうが新しくなりうる
    // （符号なしでは巨大な値になり、「2 秒回った」と誤って書いた。2026-12-22 に見つけた）
    int64_t hz = (int64_t)cpu_counter_hz();
    if (spin[me].file != file || spin[me].line != line || (int64_t)(now - spin[me].last) > hz / 100) {
        spin[me].file = file;
        spin[me].line = line;
        spin[me].start = now;
        spin[me].told = false;
    }
    spin[me].last = now;
    if (!spin[me].told && (int64_t)(now - spin[me].start) > 2 * hz) {
        spin[me].told = true;
        char b[200];
        owners(b, sizeof b);
        klog_printf("stall: core %d spinning at %s:%d for 2 s (%s)", me, file, line, b);
        // ほかのコアもロックを待って回っていると、core0_stall_check が動かない。コア 0 が割り込みを受けているかを見て調べる
        if (me != 0) {
            uint64_t t = timer_ticks(), end = cpu_counter() + cpu_counter_hz() / 20;
            while (timer_ticks() == t && cpu_counter() < end)
                ;
            if (timer_ticks() == t)
                probe_core0();
        }
    }
}

void core0_stall_check(void)
{
    static uint64_t ticks, since;
    static int told;
    uint64_t t = timer_ticks(), now = cpu_counter();
    if (t != ticks || since == 0) {
        ticks = t;
        since = now;
        told = 0;
        return;
    }
    // 2 秒・4 秒・8 秒の 3 回（同じ所にいるか、回っているかがわかるように）
    if (told < 3 && now - since > ((uint64_t)2 << told) * cpu_counter_hz()) {
        char b[200];
        owners(b, sizeof b);
        klog_printf("stall: core 0 took no timer interrupt for %d s (%s)", 2 << told, b);
        told++;
        probe_core0();
    }
}

// コア 0 の割り込みの中から呼ぶので、core0_where は今止まっている番地（ロックを持って回っているなら、その場所）
void services_stuck_note(int sec)
{
    char b[200];
    owners(b, sizeof b);
    klog_printf("stall: the services made no progress for %d s (%s)", sec, b);
}
