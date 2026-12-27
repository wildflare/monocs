// CPU（AArch64・Cortex-A53）に頼る小さな操作（2026-12-17。docs/board.md）。カーネルの CPU に頼らない部分
// （kernel・fs・net・libc・slimcc・api）は、インラインアセンブリとシステムレジスタを直接書かず、これを使う。
// 別の CPU に移すときは、os/arch/<CPU>/cpu.h を同じ名前で用意する
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "sysreg.h"

// ---- コア ----
// cpu_id() は sysreg.h（このコアの番号 0〜3）

// 回って待つ間の 1 回（ほかのハードウェアスレッドに譲る。A53 では何もしない）。
static inline void cpu_relax(void) { __asm__ volatile("yield"); }

// ロックを待って回る間の 1 回。待ち 1 回ごとに SpinWait w = {0} を置いて渡す。その 1 回の待ちが 2 秒を超えたら、
// そのコアが場所と主なロックの持ち主を記録に書く（spin_note。os/kernel/watchdog.c。2026-12-19、実機が固まる件の調べ）
typedef struct {
    uint64_t start;     // 待ち始めた時刻（cpu_counter。0 はまだ）
    bool told;
} SpinWait;
void spin_note(SpinWait *w, const char *file, int line);
static inline void cpu_relax_at(SpinWait *w, const char *file, int line) { spin_note(w, file, line); cpu_relax(); }
#define cpu_relax_wait(w) cpu_relax_at(w, __FILE__, __LINE__)

// ---- メモリの順番 ----
// コアどうしの読み書きの順番を守る（内側の共有の範囲）
static inline void cpu_barrier(void) { __asm__ volatile("dmb ish" ::: "memory"); }
// それまでの読み書き（周辺機器も）が終わるまで待つ
static inline void cpu_sync(void) { __asm__ volatile("dsb sy" ::: "memory"); }
// コンパイラにだけ順番を守らせる
static inline void cpu_compiler_barrier(void) { __asm__ volatile("" ::: "memory"); }

// ---- 眠る・起こす ----
// 書いたものを見せてから、wfe で眠っているほかのコアを起こす
static inline void cpu_wake_others(void) { __asm__ volatile("dsb sy\n\tsev" ::: "memory"); }
// 次のイベントまで眠る（ほかのコアの cpu_wake_others・割り込み・イベントストリーム）
static inline void cpu_wait_event(void) { __asm__ volatile("wfe" ::: "memory"); }
// 溜まったイベントを消す（A53 では、アトミック操作の後の wfe がすぐ戻る。2026-11-16 に実機で確かめた）
static inline void cpu_clear_events(void) { __asm__ volatile("sevl\n\twfe" ::: "memory"); }
// 溜まったイベントを消してから眠る
static inline void cpu_wait_event_fresh(void) { __asm__ volatile("sevl\n\twfe\n\twfe" ::: "memory"); }
// *p を見張りながら値を読む（溜まったイベントを消し、番地を排他モニタに置く）。値が変わらなければ
// cpu_wait_event で眠ると、ほかのコアが *p に書いたときに起きる。眠らないときは cpu_unwatch
static inline uint32_t cpu_watch32(const volatile uint32_t *p)
{
    uint32_t v;
    __asm__ volatile("sevl\n\twfe\n\tldaxr %w0, [%1]" : "=&r"(v) : "r"(p) : "memory");
    return v;
}
static inline void cpu_unwatch(void) { __asm__ volatile("clrex" ::: "memory"); }

// ---- 割り込み ----
// cpu_irq_on・cpu_irq_off（irq_enable・irq_disable は sysreg.h の古い名前）
static inline void cpu_irq_on(void) { irq_enable(); }
// FIQ: cpu_irq_off・cpu_irq_save では止まらない。コア 0 が割り込みを止めたまま固まったときに、今いる番地を調べる
// ためだけに使う（os/kernel/watchdog.c の probe_core0）
static inline void cpu_fiq_on(void) { __asm__ volatile("msr daifclr, #1" ::: "memory"); }
static inline void cpu_fiq_off(void) { __asm__ volatile("msr daifset, #1" ::: "memory"); }
static inline void cpu_irq_off(void) { irq_disable(); }
// 割り込みを止めて、前の状態を返す（cpu_irq_restore で戻す）
static inline uint64_t cpu_irq_save(void)
{
    uint64_t f = read_sysreg(daif);
    irq_disable();
    return f;
}
static inline void cpu_irq_restore(uint64_t f) { write_sysreg(daif, f); }
// 今、割り込みを止めているか
static inline bool cpu_irqs_off(void) { return (read_sysreg(daif) & DAIF_I) != 0; }

// ---- 時計（コアの中の数え続ける時計。周期は cpu_counter_hz）----
static inline uint64_t cpu_counter(void) { return read_sysreg(cntpct_el0); }
static inline uint64_t cpu_counter_hz(void) { return read_sysreg(cntfrq_el0); }

// タイマーのイベントストリーム（約 0.85ms ごとに wfe を起こす。CNTKCTL_EL1.EVNTEN）が入っているか。
// 入れる・切るのは os/board/rpi3/timer.c の cpu_event_stream
static inline bool cpu_event_stream_on(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, S3_0_C14_C1_0" : "=r"(v));    // CNTKCTL_EL1（内蔵アセンブラは名前を知らない）
    return (v & (1UL << 2)) != 0;
}

// ---- キャッシュ・MMU ----
// その番地のキャッシュラインを RAM に書き出す（残す）・書き出して捨てる
static inline void cpu_cache_clean(const void *p) { __asm__ volatile("dc cvac, %0" ::"r"(p) : "memory"); }
static inline void cpu_cache_flush(const void *p) { __asm__ volatile("dc civac, %0" ::"r"(p) : "memory"); }
// MMU（とキャッシュ）が動いているか（前は排他アクセスを使えない）
static inline bool cpu_mmu_on(void) { return (read_sysreg(sctlr_el1) & 1) != 0; }

// ---- このコアのタイマー（CNTP。割り込みはこのコアに。スレッドを時間で交代する os/kernel/sched.c）----
// at（cpu_counter の値）に割り込みを上げる・止める
static inline void cpu_timer_set(uint64_t at)
{
    write_sysreg(cntp_cval_el0, at);
    write_sysreg(cntp_ctl_el0, 1);
    isb();
}
static inline void cpu_timer_stop(void)
{
    write_sysreg(cntp_ctl_el0, 0);
    isb();
}

// ---- スレッドの番地（TLS の土台）と、このコアのスタックの基準（あふれの確かめ。os/arch/aarch64/vectors.S）----
// 今のフレームポインタ（{前の x29, 戻り先} の組を指す。AAPCS64）
static inline uint64_t cpu_frame(void)
{
    uint64_t v;
    __asm__("mov %0, x29" : "=r"(v));
    return v;
}
static inline uint64_t cpu_thread_pointer(void) { return read_sysreg(tpidr_el0); }
static inline void cpu_set_thread_pointer(uint64_t v) { write_sysreg(tpidr_el0, v); }
static inline uint64_t cpu_stack_guard(void) { return read_sysreg(tpidr_el1); }
static inline void cpu_set_stack_guard(uint64_t v) { write_sysreg(tpidr_el1, v); isb(); }

// ---- 浮動小数点の状態（<fenv.h>: 丸めの向きと、起きた例外の印）----
// 上の 32 ビットが FPCR、下の 32 ビットが FPSR。0 が、プログラムの始まりの状態（いちばん近い値への丸め、印なし）
static inline uint64_t cpu_fp_state(void) { return read_sysreg(fpcr) << 32 | (uint32_t)read_sysreg(fpsr); }
static inline void cpu_set_fp_state(uint64_t v)
{
    write_sysreg(fpcr, v >> 32);
    write_sysreg(fpsr, v & 0xFFFFFFFF);
}

// システム制御レジスタ（起動の表示）
static inline uint64_t cpu_system_control(void) { return read_sysreg(sctlr_el1); }
