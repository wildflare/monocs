// 例外処理
#pragma once

#include <stdint.h>

// vectors.S が作るフレーム。配置を変えるときは vectors.S の FRAME_* も直す。
struct trap_frame {
    uint64_t x[31];
    uint64_t elr;
    uint64_t spsr;
    uint64_t esr;
    uint64_t far;
    uint64_t fpsr;
    uint64_t fpcr;
    uint64_t pad;
    __uint128_t q[32];
};

enum exception_type {
    EXC_SYNC = 0,
    EXC_IRQ = 1,
    EXC_FIQ = 2,
    EXC_SERROR = 3,
};

void exception_init(void);

// メールボックス 0 のビット（1 は仕事の中断。os/kernel/smp.c）
#define SVC_STUCK_MBOX_BIT 4    // サービスの関数が長く戻らない（os/kernel/svc.c の svc_tick）
#define PMU_MBOX_BIT 16         // perf -s: サービスのコアで数え始める・止める（os/arch/aarch64/pmu.c）
#define CANCEL_MBOX_BIT 32      // pthread_cancel（os/libc/pthread.c の pthr_cancel_irq）
#define SCHED_MBOX_BIT 8        // スレッドが足された（os/kernel/sched.c。交代のタイマーを入れる）

// コア 0 が最後の割り込みのときにいた番地と x30（シェルが止まったときの調べ）
void core0_where(uint64_t *pc, uint64_t *lr);
// コア 0 が FIQ（board_probe_core0）を受けたときにいた所。seq は受けるたびに増える
#define CORE0_PROBE_FRAMES 8
typedef struct {
    volatile uint32_t seq;
    int n;
    uint64_t pc, lr, spsr, from[CORE0_PROBE_FRAMES];
} Core0Probe;
void core0_probe_get(Core0Probe *out);

// run -d のデバッガー（os/arch/aarch64/debug.c）が置く。BRK・アプリの例外・コア 0 のタイマー割り込み（ロックなし）
extern bool (*debug_brk_hook)(struct trap_frame *f);
extern void (*debug_fault_hook)(struct trap_frame *f);
extern void (*debug_irq_hook)(struct trap_frame *f);
