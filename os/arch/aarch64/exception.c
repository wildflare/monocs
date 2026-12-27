// 例外の振り分けと、同期例外の表示
// 出典: ARM DDI 0487 D13.2.37（ESR_EL1）

#include "board.h"
#include "../../slimcc/run.h"
#include "../../kernel/klog.h"
#include <stddef.h>
#include <stdatomic.h>
#include "../../kernel/contap.h"
#include "exception.h"
#include "../../kernel/watchdog.h"
#include "../../kernel/lock.h"
#include "../../kernel/memory.h"
#include "mmu.h"
#include "pmu.h"
#include "../../kernel/app.h"
#include "../../kernel/smp.h"
#include "sysreg.h"
#include "irq.h"
#include "uart.h"
#include "fault.h"
#include "cpu.h"

uint64_t irq_counts[4];     // コアごとに受けた割り込みの数（top。os/kernel/sysstat.c）

// コア 0 が最後の割り込みのときにいた番地と x30（2026-11-17。シェルが止まったときに、sshd が知らせる。
// OS API の monocs_core0_where）
static volatile uint64_t core0_pc, core0_lr;

void core0_where(uint64_t *pc, uint64_t *lr)
{
    *pc = core0_pc;
    *lr = core0_lr;
}

// コア 0 が FIQ（board_probe_core0）を受けたときにいた番地と呼び出し元。割り込みを止めたまま固まっていても取れる。
// ここでは記録（klog）に書かない（そのロックを持って固まっているかもしれない）。書くのは頼んだコア
static Core0Probe probe;

void core0_probe_get(Core0Probe *out)
{
    *out = probe;
}

static void probe_take(const struct trap_frame *f)
{
    board_probe_taken();
    probe.pc = f->elr;
    probe.lr = f->x[30];
    probe.spsr = f->spsr;
    int n = 0;
    uint64_t fp = f->x[29];
    while (n < CORE0_PROBE_FRAMES && fp >= 0x80000 && fp < memory_heap_end() && !(fp & 7) && mmu_readable(fp)) {
        const uint64_t *fr = (const uint64_t *)fp;
        probe.from[n++] = fr[1];
        if (fr[0] <= fp)
            break;
        fp = fr[0];
    }
    probe.n = n;
    cpu_barrier();
    probe.seq++;
}

static_assert(offsetof(struct trap_frame, elr) == 248);
static_assert(offsetof(struct trap_frame, esr) == 264);
static_assert(offsetof(struct trap_frame, fpsr) == 280);
static_assert(offsetof(struct trap_frame, q) == 304);
static_assert(sizeof(struct trap_frame) == 816);

extern char exception_vectors[];

// スタックがあふれたときに使う、コアごとの非常用のスタック（vectors.S の OVERFLOW_STACK と一致させる）
#define OVERFLOW_STACK  16384
#define EXC_OVERFLOW    16
alignas(16) uint8_t exception_overflow_stacks[4][OVERFLOW_STACK];

// ESR_EL1 の EC（例外クラス）
#define ESR_EC_SHIFT        26
#define ESR_EC_MASK         0x3F
#define EC_UNKNOWN          0x00
#define EC_SVC64            0x15
#define EC_INST_ABORT_CUR   0x21
#define EC_PC_ALIGN         0x22
#define EC_DATA_ABORT_CUR   0x25
#define EC_SP_ALIGN         0x26
#define EC_BRK64            0x3C

static const char *type_names[16] = {
    "Sync", "IRQ", "FIQ", "SError",
    "Sync (SP_EL0)", "IRQ (SP_EL0)", "FIQ (SP_EL0)", "SError (SP_EL0)",
    "Sync (lower EL64)", "IRQ (lower EL64)", "FIQ (lower EL64)", "SError (lower EL64)",
    "Sync (lower EL32)", "IRQ (lower EL32)", "FIQ (lower EL32)", "SError (lower EL32)",
};

static const char *ec_name(uint32_t ec)
{
    switch (ec) {
    case EC_UNKNOWN:        return "undefined instruction";
    case EC_SVC64:          return "SVC";
    case EC_INST_ABORT_CUR: return "instruction abort";
    case EC_PC_ALIGN:       return "PC alignment fault";
    case EC_DATA_ABORT_CUR: return "data abort";
    case EC_SP_ALIGN:       return "SP alignment fault";
    case EC_BRK64:          return "BRK";
    default:                return "?";
    }
}

// 止まった原因（わからなければ例外の種類）。データアボートは ESR の DFSC（D13.2.37）から: 読み出し専用のカーネル、
// ガードページ、0 番地
static const char *cause_of(const struct trap_frame *f)
{
    uint32_t ec = (f->esr >> ESR_EC_SHIFT) & ESR_EC_MASK;
    if (ec != EC_DATA_ABORT_CUR && ec != EC_INST_ABORT_CUR)
        return ec_name(ec);
    uint32_t fsc = f->esr & 0x3F;
    for (int c = 0; c < 4; c++)
        if (f->far - mmu_stack_guard(c) < MMU_STACK_GUARD_SIZE)
            return "stack overflow (the stack guard page)";
    if (fsc >= 0x0C && fsc <= 0x0F)
        return ec == EC_INST_ABORT_CUR ? "tried to run data as code: a bad function pointer, or memory without PROT_EXEC"
                                       : "write to read-only memory: code, a string literal, or a constant";
    if (f->far < 0x1000)
        return "NULL pointer";
    if (fsc >= 0x04 && fsc <= 0x07)
        return "no memory there: a wild pointer, or outside the program's variables or heap";
    return ec_name(ec);
}

static bool has_address(const struct trap_frame *f)
{
    uint32_t ec = (f->esr >> ESR_EC_SHIFT) & ESR_EC_MASK;
    return ec == EC_DATA_ABORT_CUR || ec == EC_INST_ABORT_CUR;
}

// 例外の内容（レジスタも）を出す。screen なら画面に（klog_tee_begin の間なら記録にも）、でなければ記録（dmesg）だけに
static void put(bool screen, const char *s)
{
    if (screen) {
        uart_puts(s);
        return;
    }
    while (*s)
        klog_console_char(*s++, true);
}

static void put_hex(bool screen, const char *label, uint64_t v)
{
    char b[19] = "0x";
    for (int i = 0; i < 16; i++)
        b[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    b[18] = '\0';
    put(screen, label);
    put(screen, b);
}

static void dump_frame(uint64_t type, const struct trap_frame *f, bool screen)
{
    put(screen, "\n*** exception: ");
    put(screen, type < 16 ? type_names[type] : "?");
    put(screen, " / ");
    put(screen, ec_name((f->esr >> ESR_EC_SHIFT) & ESR_EC_MASK));
    put_hex(screen, "\n ESR ", f->esr);
    put_hex(screen, "  ELR ", f->elr);
    put_hex(screen, "\n FAR ", f->far);
    put_hex(screen, "  SPSR ", f->spsr);
    if (has_address(f)) {
        put(screen, "\n (");
        put(screen, cause_of(f));
        put(screen, ")");
    }
    put_hex(screen, "\n SP  ", (uint64_t)f + sizeof(*f));
    for (int i = 0; i < 31; i++) {
        char label[] = "  x00 ";
        label[3] = (char)('0' + i / 10);
        label[4] = (char)('0' + i % 10);
        put(screen, i % 2 == 0 ? "\n" : " ");
        put_hex(screen, label + 1, f->x[i]);
    }
    put(screen, "\n");
}

// 内容を記録（dmesg）だけに残す。画面には原因と行だけを出す（2026-12-27。レジスタの値はふだん要らない）
static void log_frame(uint64_t type, const struct trap_frame *f)
{
    klog_tee_begin();
    dump_frame(type, f, false);
    klog_tee_end();
}

// コア 1〜3 で止まった。スレッドならアプリ全体が止まり、原因と行は os/slimcc/run.c が出す。ほかのコアの仕事・
// サービスなら、アプリはそのまま続く（アプリの止まった場所として記録しない）ので、その場で 1 行だけ画面に出す
static void core_stopped(uint64_t type, struct trap_frame *f, const char *cause)
{
    if (smp_on_thread()) {
        fault_record(f, cause, has_address(f));
    } else {
        uart_puts("\n*** core ");
        uart_putdec(cpu_id());
        uart_puts(" stopped by exception: ");
        uart_puts(cause);
        put_hex(true, " (pc ", f->elr);
        uart_puts(")\n");
    }
    klog_tee_begin();
    put(false, "\n*** core ");
    put(false, (const char[]){(char)('0' + cpu_id()), '\0'});
    dump_frame(type, f, false);
    klog_tee_end();
    smp_fault(&f->elr);
}

bool (*debug_brk_hook)(struct trap_frame *f);
void (*debug_fault_hook)(struct trap_frame *f);
void (*debug_irq_hook)(struct trap_frame *f);

static void handle_sync(uint64_t type, struct trap_frame *f)
{
    uint32_t ec = (f->esr >> ESR_EC_SHIFT) & ESR_EC_MASK;

    // run -d のブレークポイント（os/arch/aarch64/debug.c）
    bool (*brk)(struct trap_frame *) = debug_brk_hook;
    if (ec == EC_BRK64 && type == EXC_SYNC && brk && brk(f))
        return;

    // BRK は内容を表示して次の命令から再開する（デバッグ用のブレークポイント）
    if (ec == EC_BRK64 && type == EXC_SYNC) {
        dump_frame(type, f, true);
        f->elr += 4;
        return;
    }

    // コア 1〜3: そのコアの仕事を止めて待機に戻す
    if (cpu_id() != 0) {
        core_stopped(type, f, cause_of(f));
        return;
    }

    // run -d: 止めて調べさせてから（os/arch/aarch64/debug.c）
    void (*fh)(struct trap_frame *) = debug_fault_hook;
    if (fh && app_is_running() && type == EXC_SYNC)
        fh(f);
    // アプリの実行中なら、内容を記録に残してシェルへ戻す（端末のモードを戻し、代わりの画面から出る）。画面に出す
    // 原因と場所は、アプリが終わった後で、関数名に直して出す（os/slimcc/run.c）
    if (app_is_running()) {
        term_modes_restore_base();
        fault_record(f, cause_of(f), has_address(f));
        log_frame(type, f);
        app_abort_from_exception(&f->elr, APP_FAULTED);
        return;
    }
    klog_tee_begin();
    dump_frame(type, f, true);  // この後は再起動するので、画面にもすべて出す
    klog_tee_end();
    kernel_halt("exception in the kernel");     // 数秒後に再起動する（os/kernel/watchdog.c）
}

// Ctrl-C で止めた場所と、フレームポインタ（x29）をたどった呼び出し元を表示する（デバッグ用）。
// アドレスは、GCC 版は nm build/kernel.elf、slimcc 版は build/kslim/kernel.map で関数に直せる
static void print_interrupted_at(const struct trap_frame *f)
{
    fault_record(f, nullptr, false);    // 関数名に直した表示は、アプリが終わった後で（os/slimcc/run.c）
    uart_puts("\n");
    uart_puts(uart_interrupt_key_name());
    uart_puts(" at ");
    uart_puthex(f->elr);
    uart_puts(", called from");
    uint64_t fp = f->x[29];
    uint64_t lo = 0x80000;
    for (int i = 0; i < 8 && fp >= lo && fp < memory_heap_end() && !(fp & 7); i++) {
        const uint64_t *frame = (const uint64_t *)fp;
        uart_puts(" ");
        uart_puthex(frame[1]);
        if (frame[0] <= fp)
            break;
        fp = frame[0];
    }
    uart_puts("\n");
}

// スタックがあふれた（vectors.S が非常用のスタックに切り替えた）。元のスタックには戻れないので、
// 割り込みでも同期例外でも、アプリ（コア 1〜3 は仕事）を止める。カーネルなら止まる
static void handle_overflow(uint64_t type, struct trap_frame *f)
{
    if (cpu_id() != 0) {
        core_stopped(type, f, "stack overflow");
        return;
    }
    if (app_is_running()) {
        term_modes_restore_base();
        fault_record(f, "stack overflow", false);
        log_frame(type, f);
        app_abort_from_exception(&f->elr, APP_FAULTED);
        return;
    }
    klog_tee_begin();
    uart_puts("\n*** stack overflow");
    dump_frame(type, f, true);
    klog_tee_end();
    kernel_halt("stack overflow in the kernel");
}

void handle_exception(uint64_t type, struct trap_frame *frame)
{
    if (type & EXC_OVERFLOW) {
        handle_overflow(type & ~(uint64_t)EXC_OVERFLOW, frame);
        return;
    }
    switch (type) {
    case EXC_SYNC:
    case EXC_SYNC + 4:
        handle_sync(type, frame);
        return;
    case EXC_IRQ:
        irq_counts[cpu_id() & 3]++;     // コアごとの割り込みの数（top）
        if (cpu_id() != 0) {
            smp_handle_irq(&frame->elr); // コア 1〜3 はメールボックス（仕事の中断）だけ
            return;
        }
        pmu_set_irq_frame(frame->elr, frame->x[29], frame->x[30]);  // perf record（os/arch/aarch64/pmu.c）
        core0_pc = frame->elr;
        core0_lr = frame->x[30];
        cpu_fiq_on();   // 割り込みの処理の中で固まっても調べられるように。戻る前に止める（ELR・SPSR を戻す途中で来ると壊れる）
        irq_dispatch();
        cpu_fiq_off();
        // run -d の Ctrl-C（os/arch/aarch64/debug.c）
        void (*ih)(struct trap_frame *) = debug_irq_hook;
        if (ih && lock_depth(0) == 0)
            ih(frame);
        // ロックを持っている間（malloc や SD カードの読み書きの途中）は、次のタイマー割り込みまで待つ
        if (app_interrupt_pending() && lock_depth(0) == 0) {
            enum app_result why = app_pending_reason();     // Ctrl-C か、スレッドからの exit・例外
            term_modes_restore_base();
            if (why == APP_INTERRUPTED)
                print_interrupted_at(frame);
            app_abort_from_exception(&frame->elr, why);
        } else if (lock_depth(0) == 0 && (app_timeout_due() || slimcc_watch_due())) {
            // シェルの timeout の期限（Linux の timeout と同じく、何も表示しない。終了の値 124 は timeout が返す）か、
            // run -w のソースが書き換わった（os/slimcc/run.c）
            term_modes_restore_base();
            app_abort_from_exception(&frame->elr, APP_TIMEDOUT);
        }
        return;
    case EXC_FIQ:
        if (cpu_id() == 0) {
            probe_take(frame);
            return;
        }
        [[fallthrough]];
    default:
        klog_tee_begin();
        dump_frame(type, frame, true);
        kernel_halt("unexpected exception");
    }
}

void exception_init(void)
{
    // vectors.S がスタックのあふれを調べるため、このコアのガードページの先頭を TPIDR_EL1 に置く
    write_sysreg(tpidr_el1, mmu_stack_guard(cpu_id()));
    write_sysreg(vbar_el1, exception_vectors);
    isb();
}
