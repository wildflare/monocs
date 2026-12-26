// run -d: アプリの中で止めて調べるデバッガー（2026-12-04。ユーザーと合意: gdb に似たコマンドを Monocs の中で）。
//
// しくみ: アプリは OS と同じ EL1 で動くので、止めたい番地の命令を BRK（BRK_STOP）に書き換え、その例外
// （os/arch/aarch64/exception.c の debug_brk_hook）の中で (mdb) のコマンドを受ける。待つ間は割り込みを受ける。
// 止まった後に進めるときは、そこに BRK を置いたまま、元の命令だけを別の場所（コアごとの dbg_slot）で動かしてから
// 戻る（displaced。分岐・adr・adrp・ldr のリテラルは、レジスタの値から計算する）。
// next・step・finish は一時的な BRK で: next は今の関数の「別の行の始まり」と戻り先、step はそれに加えて
// すべての関数の最初の行、finish は戻り先。戻り先は呼び出し元のフレーム（x29）が合うときだけ止まる（再帰）。
// Ctrl-C は、アプリのコードの中なら次のタイマー割り込みでその場で、OS の中（printf・sleep など）なら、
// すべての行の始まりに一時的な BRK を置いて次の行で止める。
// 変数は run -g と同じ表（cc/gen_debug.c の emit_dbg_table。型の形で構造体のメンバー・配列・ポインタをたどる）。
// ほかのコアのスレッドは止めない（BRK に当たっても、元の命令を動かして続ける）。

#include <stdlib.h>
#include <string.h>
#include "../../kernel/app.h"
#include "exception.h"
#include "../../kernel/spin.h"
#include "debug_int.h"

#define IMM_STOP    0x7D0
#define IMM_BACK    0x7D1
struct debug_state dbg;

// ---- 進め方の予定 ----

void dbg_temp_add(uint64_t a, int kind, uint64_t fp)
{
    if (!dbg_in_image(a))
        return;
    if (!dbg_grow(&dbg.temps, dbg.ntemps, &dbg.captemps, sizeof *dbg.temps))
        return;
    dbg.temps[dbg.ntemps++] = (Temp){a, (uint8_t)kind, fp};
}

// 今のフレーム（pc・fp）から next・step
void dbg_plan_next(uint64_t pc, uint64_t fp, bool step)
{
    dbg.ntemps = 0;
    const char *file = nullptr;
    int line = 0;
    dbg_line_of(pc, &file, &line);
    uint64_t fn = dbg_fn_of(pc);
    // 今いる行のかけらの始まり（ループで戻ってきたら止まる）。同じ行のほかのかけらでは止まらない
    uint64_t cur_start = 0;
    for (int i = 0; i < dbg.nls; i++)
        if (dbg.ls[i].fn == fn && dbg.ls[i].addr <= pc)
            cur_start = dbg.ls[i].addr;
    for (int i = 0; i < dbg.nls; i++) {
        if (dbg.ls[i].fn != fn)
            continue;
        if (file && dbg.ls[i].line == line && !strcmp(dbg.ls[i].file, file) && dbg.ls[i].addr != cur_start)
            continue;
        dbg_temp_add(dbg.ls[i].addr, K_LINE, fp);
    }
    // 戻り先（呼び出し元のフレームに戻ったときだけ）
    uint64_t rec[2];
    if (!(fp & 7) && dbg_mem_read(fp, rec, 16))
        dbg_temp_add(rec[1], K_RET, rec[0]);
    if (step) {
        for (int i = 0; i < dbg.nls; i++)
            if (i == 0 || dbg.ls[i].fn != dbg.ls[i - 1].fn)
                dbg_temp_add(dbg.ls[i].addr, K_ENTRY, 0);
    }
}

static void plan_interrupt(void)
{
    for (int i = 0; i < dbg.nls; i++)
        dbg_temp_add(dbg.ls[i].addr, K_ANY, 0);
}

// ---- 止まったとき（例外の中）----

static void irq_on(void) { __asm__ volatile("msr daifclr, #2" ::: "memory"); }

static void irq_off(void) { __asm__ volatile("msr daifset, #2" ::: "memory"); }

// プログラムを止めて終わる（quit）
static void kill_program(struct trap_frame *f)
{
    dbg.killed = true;
    dbg_remove_all();
    dbg.ntemps = 0;
    dbg.nbps = 0;
    app_request_abort(APP_EXITED, 128 + 9, false);
    app_abort_from_exception(&f->elr, APP_EXITED);
}

// 止まった所で調べ始める: 置いた BRK をすべて外し、割り込みを入れる（キーを受けるため）
static void begin_stop(struct trap_frame *f)
{
    dbg_remove_all();
    dbg.ntemps = 0;
    dbg.frame_sel = 0;
    dbg_cur_f = f;
    dbg.in_repl = true;
    irq_on();
}

// 止まった: 場所を出して、コマンドを受ける。進めるなら予定を置いて pc の命令を動かす
static void stop_here(struct trap_frame *f, const char *why, int bpnum)
{
    begin_stop(f);
    if (why)
        printf("\n%s\n", why);
    const char *file;
    int line;
    bool known = dbg_line_of(f->elr, &file, &line);
    uint64_t fn = dbg_fn_of(f->elr);
    if (bpnum)
        printf("\nBreakpoint %d, ", bpnum);
    if (bpnum || why || fn != dbg.last_fn || !known) {
        printf("%s", dbg_fn_name(f->elr));
        if (known)
            printf(" at %s:%d", dbg_base_name(file), line);
        printf("\n");
    }
    dbg.last_fn = fn;
    if (known) {
        dbg_print_line(file, line);
        dbg.list_file = file;
        dbg.list_line = line;
    }
    fflush(stdout);
    int r = dbg_repl(true);
    irq_off();
    dbg.in_repl = false;
    dbg_cur_f = nullptr;
    if (r == R_QUIT) {
        kill_program(f);
        return;
    }
    dbg_apply();
    dbg_step_over(f);
}

// BRK（os/arch/aarch64/exception.c）。自分のものなら true
// 進めるのをやめて止まる。new_fn: 関数の名前も出し直す
static void stop_at(struct trap_frame *f, const char *why, int bpnum, bool new_fn)
{
    if (new_fn)
        dbg.last_fn = 0;
    dbg.mode = M_CONT;
    stop_here(f, why, bpnum);
}

// pc にブレークポイントがあれば止まる
static bool hit_breakpoint(struct trap_frame *f, uint64_t pc)
{
    for (int i = 0; i < dbg.nbps; i++) {
        Breakpoint *b = &dbg.bps[i];
        if (!b->enabled || b->addr != pc)
            continue;
        b->hits++;
        int num = b->num;
        if (b->temporary) {
            printf("\nTemporary breakpoint %d, ", num);
            memmove(b, b + 1, (size_t)(dbg.nbps - i - 1) * sizeof *b);
            dbg.nbps--;
            stop_at(f, nullptr, 0, true);
        } else {
            stop_at(f, nullptr, num, false);
        }
        return true;
    }
    return false;
}

// 関数から戻ってきた（K_RET）。finish ならここで止まり、next・step なら呼び出し元の次の行まで進める
static bool returned(struct trap_frame *f, uint64_t pc, uint32_t orig)
{
    if (dbg.mode == M_FINISH) {
        stop_at(f, nullptr, 0, true);
        return true;
    }
    const char *file;
    int line;
    if (!dbg_line_of(pc, &file, &line))
        return false;
    dbg_remove_all();
    dbg_plan_next(pc, f->x[29], dbg.mode == M_STEP);
    // 呼び出し元の行の残りは同じ行なので飛ばす。戻り先そのものは止まる場所に入れない
    dbg_apply();
    dbg_run_insn(f, pc, orig);
    return true;
}

// 進め方の予定（next・step・finish・Ctrl-C）で pc に置いたものなら、それに従う
static bool hit_temp(struct trap_frame *f, uint64_t pc, uint32_t orig)
{
    for (int i = 0; i < dbg.ntemps; i++) {
        const Temp *t = &dbg.temps[i];
        if (t->addr != pc)
            continue;
        // K_LINE・K_RET は、同じフレームのときだけ（再帰の別の呼び出しでは止まらない）
        if ((t->kind == K_LINE || t->kind == K_RET) && f->x[29] != t->fp)
            continue;
        if (t->kind == K_RET) {
            if (returned(f, pc, orig))
                return true;
            continue;
        }
        stop_at(f, t->kind == K_ANY ? "Program received Ctrl-C." : nullptr, 0, false);
        return true;
    }
    return false;
}

static bool on_brk(struct trap_frame *f)
{
    if (!dbg.active)
        return false;
    uint32_t imm = (uint32_t)(f->esr & 0xFFFF);
    int c = (int)cpu_id();
    if (imm == IMM_BACK && f->elr == (uint64_t)&dbg_slot[c][1]) {
        f->elr = dbg_slot_pc[c] + 4;
        return true;
    }
    if (imm != IMM_STOP)
        return false;
    uint64_t pc = f->elr;
    uint32_t orig;
    // 外したところ（ほかのコアが止めた）なら、もう一度その命令から。違えばアプリの BRK
    if (!dbg_orig_at(pc, &orig))
        return orig != BRK_STOP;
    // ほかのコア（スレッド）は止めない: 元の命令を動かして続ける
    bool ours = c == 0 && app_depth() == dbg.depth && !dbg.in_repl;
    if (!ours || (!hit_breakpoint(f, pc) && !hit_temp(f, pc, orig)))
        dbg_run_insn(f, pc, orig);
    return true;
}

// アプリの例外（os/arch/aarch64/exception.c）: 止めて調べさせる。戻ったら、いつもの例外の表示とアプリの終わり
static void on_fault(struct trap_frame *f)
{
    if (!dbg.active || cpu_id() != 0 || app_depth() != dbg.depth || dbg.in_repl)
        return;
    int c = 0;
    if (f->elr == (uint64_t)&dbg_slot[c][0])
        f->elr = dbg_slot_pc[c];        // 元の命令を別の場所で動かしていた
    if (!dbg_in_image(f->elr))
        return;
    begin_stop(f);
    printf("\nProgram received an exception (SIGSEGV).\n");
    dbg_print_where("", f->elr, true);
    const char *file;
    int line;
    if (dbg_line_of(f->elr, &file, &line)) {
        dbg_print_line(file, line);
        dbg.list_file = file;
        dbg.list_line = line;
    }
    printf("The program cannot continue; 'quit' or 'continue' ends it.\n");
    fflush(stdout);
    dbg_repl(true);
    irq_off();
    dbg.in_repl = false;
    dbg_cur_f = nullptr;
    dbg.nbps = 0;
}

// Ctrl-C（os/kernel/app.c の app_request_interrupt）: 止める合図だけ
static bool on_interrupt_key(void)
{
    if (!dbg.active || !dbg.started || dbg.in_repl || app_depth() != dbg.depth)
        return false;
    dbg.intr_req = true;
    return true;
}

// コア 0 のタイマー割り込み（ロックを持っていないとき）
static void on_irq(struct trap_frame *f)
{
    if (!dbg.intr_req || dbg.in_repl || app_depth() != dbg.depth)
        return;
    dbg.intr_req = false;
    const char *file;
    int line;
    if (dbg_in_image(f->elr) && dbg_line_of(f->elr, &file, &line)) {
        dbg.mode = M_CONT;
        stop_here(f, "Program received Ctrl-C.", 0);
        return;
    }
    // OS の中（printf・sleep など）: 次の行の始まりで止める
    plan_interrupt();
    dbg_apply();
}

// ---- 始めと終わり ----

// 1 回の run -d の間だけ持つものを、すべて解放する
static void session_free(void)
{
    exec_write_end();
    free(dbg.ls);
    free(dbg.bps);
    free(dbg.temps);
    free(dbg_ins);
    dbg_ins = nullptr;
    dbg_capins = dbg_nins = 0;
    free(dbg_src_text);
    free(dbg_src_lines);
    dbg_src_text = nullptr;
    dbg_src_lines = nullptr;
    dbg_src_name = nullptr;
    memset(&dbg, 0, sizeof dbg);
}

bool debug_session_begin(SlimccImage *img, const char *path)
{
    if (!dbg_slot && !(dbg_slot = exec_alloc(SMP_MAX_CORES * sizeof *dbg_slot, EXEC_CODE, EXEC_KEEP))) {
        printf("mdb: out of memory\n");
        return false;
    }
    memset(&dbg, 0, sizeof dbg);
    dbg.img = img;
    dbg.path = path;
    void *mem;
    size_t size;
    slimcc_image_range(img, SLIMCC_CODE, &mem, &size);
    dbg.lo = (uint64_t)mem;
    dbg.hi = dbg.lo + size;
    dbg.depth = app_depth() + 1;
    dbg_build_lines();
    dbg_nins = 0;
    void *m = slimcc_symbol(img, "main");
    const char *file;
    int line;
    if (m && dbg_line_of(dbg_fn_first_line((uint64_t)m), &file, &line)) {
        dbg.list_file = file;
        dbg.list_line = line;
    }
    printf("mdb: debugging %s (%d lines). 'run' starts it, 'help' shows the commands.\n", path, dbg.nls);
    dbg.active = true;
    exec_write_begin();     // BRK を書く。session_free まで
    int r = dbg_repl(false);
    if (r == R_QUIT) {
        session_free();
        return false;
    }
    dbg.started = true;
    debug_brk_hook = on_brk;
    debug_fault_hook = on_fault;
    debug_irq_hook = on_irq;
    debug_intr_hook = on_interrupt_key;
    dbg_apply();
    return true;
}

void debug_session_end(int status, bool faulted)
{
    debug_brk_hook = nullptr;
    debug_fault_hook = nullptr;
    debug_irq_hook = nullptr;
    debug_intr_hook = nullptr;
    dbg_remove_all();
    dbg.active = false;
    if (dbg.killed)
        printf("[program killed]\n");
    else if (!faulted)
        printf("[program exited with status %d]\n", status);
    session_free();
}
