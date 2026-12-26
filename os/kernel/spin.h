// 短い間だけ持つ、回って待つロック（2026-12-22 に 1 つにまとめた。前はファイルごとに同じものを書いていた）。
// 重ねて取れない。中で眠らない・ほかのロックを待たない。割り込みの処理も取るものは、必ず _irq の付くほうで
// （持ったまま同じコアの割り込みが取りに来ると、抜けられない）。重ねて取れるもの・長く持つものは lock.h の klock。
// 2 秒以上抜けられなければ、取ろうとした所（ファイル:行）が記録に残る（cpu_relax_wait。os/kernel/watchdog.c）
#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include "cpu.h"

static inline void spin_lock_at(atomic_flag *l, const char *file, int line)
{
    SpinWait w = {0};
    while (atomic_flag_test_and_set_explicit(l, memory_order_acquire))
        cpu_relax_at(&w, file, line);
}
#define spin_lock(l) spin_lock_at(l, __FILE__, __LINE__)

static inline void spin_unlock(atomic_flag *l)
{
    atomic_flag_clear_explicit(l, memory_order_release);
}

// 割り込みを止めて取る。返した値を spin_unlock_irq に渡して戻す
static inline uint64_t spin_lock_irq_at(atomic_flag *l, const char *file, int line)
{
    uint64_t daif = cpu_irq_save();
    spin_lock_at(l, file, line);
    return daif;
}
#define spin_lock_irq(l) spin_lock_irq_at(l, __FILE__, __LINE__)

static inline void spin_unlock_irq(atomic_flag *l, uint64_t daif)
{
    spin_unlock(l);
    cpu_irq_restore(daif);
}
