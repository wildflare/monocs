// メモリ管理
// カーネルの後ろから、ARM が使える RAM の終わりまでをヒープとする。カーネル用は下から上へ sbrk で、
// アプリ用は上から下へ memory_app_grow で切り出す（ぶつかったら、どちらも広げられない）。
// 割り当て・解放は os/libc/malloc.c（TLSF）。

#include <errno.h>
#include <unistd.h>
#include "board.h"
#include "memory.h"
#include "mmu.h"
#include "klog.h"
#include "timer.h"
#include "../libc/heap.h"
#include "uart.h"
#include "cpu.h"

// ---- 使っていないところを無効にする（2026-12-26） ----
// カーネル用の終わりとアプリ用の下端の間を、2MB のブロックの単位で無効にしておき、広げるときに有効にする。
// でたらめな番地への読み書きが、空いているメモリに当たれば、その場で例外になる。呼ぶのは malloc のロックの中だけ
#define BLOCK   MMU_EXEC_BLOCK
static uintptr_t hole_lo, hole_hi;      // 今、無効なところ

static void set_valid(uintptr_t from, uintptr_t to, bool on)
{
    if (from < to)
        mmu_set_valid(from, to - from, on);
}

static uintptr_t max_of(uintptr_t a, uintptr_t b) { return a > b ? a : b; }
static uintptr_t min_of(uintptr_t a, uintptr_t b) { return a < b ? a : b; }

// 無効なところを、[brk, low) に入る 2MB のブロックに合わせる
static void fit_hole(uintptr_t brk, uintptr_t low)
{
    uintptr_t lo = (brk + BLOCK - 1) & ~(BLOCK - 1), hi = max_of(low & ~(BLOCK - 1), lo);
    set_valid(hole_lo, min_of(lo, hole_hi), true);
    set_valid(max_of(hi, hole_lo), hole_hi, true);
    set_valid(lo, min_of(hi, hole_lo), false);
    set_valid(max_of(lo, hole_hi), hi, false);
    hole_lo = lo;
    hole_hi = hi;
}

// カーネル用のヒープの中の、大きな空き（os/libc/malloc.c の malloc_park_free）
void memory_park(uintptr_t from, uintptr_t to, bool on) { set_valid(from, to, !on); }

// linker.ld で定義
extern char __heap_start[];

static uintptr_t heap_end;
static uintptr_t heap_brk;
static uintptr_t app_top, app_low;  // アプリ用のヒープ [app_low, app_top)

void memory_init(void)
{
    uint64_t base, size;

    if (!board_ram(&base, &size)) {
        uart_puts("memory: mailbox failed, system halted\n");
        uart_flush(); // 止まる前に、送信バッファの表示を送り切る
        for (;;)
            cpu_wait_event();
    }
    // QEMU は RAM が 1GB あるので、MMU でマップした範囲に収める
    heap_end = (uintptr_t)base + size;
    if (heap_end > BOARD_RAM_END)
        heap_end = BOARD_RAM_END;
    heap_brk = (uintptr_t)__heap_start;
    app_top = app_low = heap_end & ~(uintptr_t)0xFFF;
    set_valid((heap_end + BLOCK - 1) & ~(BLOCK - 1), BOARD_RAM_END, false);     // GPU のメモリ（使わない）
    hole_lo = hole_hi = (heap_brk + BLOCK - 1) & ~(BLOCK - 1);
    fit_hole(heap_brk, app_low);
}

uintptr_t memory_heap_start(void) { return (uintptr_t)__heap_start; }
uintptr_t memory_heap_end(void) { return heap_end; }
size_t memory_heap_used(void) { return heap_brk - (uintptr_t)__heap_start; }
uintptr_t memory_heap_brk(void) { return heap_brk; }
uintptr_t memory_app_low(void) { return app_low; }
uintptr_t memory_app_top(void) { return app_top; }
void memory_app_reset(void)
{
    app_low = app_top;
    fit_hole(heap_brk, app_low);
}

// 入れ子のアプリ（system()）: 子のアプリ用のヒープは、親の領域のすぐ下から始める。終わったら（memory_app_reset
// の後に）親の領域に戻す。子の間、親の領域は広がらない（親は system() から戻るのを待っている）
#define APP_NEST_MAX 8
static uintptr_t saved_top[APP_NEST_MAX];
static int nest;

bool memory_app_push(void)
{
    if (nest == APP_NEST_MAX)
        return false;
    saved_top[nest++] = app_top;
    app_top = app_low;
    return true;
}

void memory_app_pop(void)
{
    if (nest > 0)
        app_top = saved_top[--nest];
}

// ヒープ（カーネル用とアプリ用の間）の残りが LOW_MB を切ったら dmesg に 1 回書く（2026-11-20。止まる前に気づけるように。
// LOW_MB の 2 倍より空いたら、また書けるように戻す）
#define LOW_MB 32
static bool low_warned;

static void check_low(void)
{
    size_t left = app_low - heap_brk;
    if (!low_warned && left < (size_t)LOW_MB << 20) {
        low_warned = true;
        klog_printf("memory: the heap is nearly full: %zu MB left (kernel heap %zu MB, app heap %zu MB)", left >> 20,
                    (heap_brk - (uintptr_t)__heap_start) >> 20, (app_top - app_low) >> 20);
    } else if (low_warned && left > (size_t)(2 * LOW_MB) << 20) {
        low_warned = false;
    }
}

// 確保できなかった（os/libc/malloc.c から。malloc のロックの中）。dmesg に書く（続けて失敗するので 1 秒に 1 回まで）
void malloc_out_of_memory(size_t n, bool app, size_t k_in_use, size_t a_in_use)
{
    static uint64_t last_us;
    static unsigned skipped;
    uint64_t now = timer_now_us();
    if (last_us && now - last_us < 1000000) {
        skipped++;
        return;
    }
    last_us = now;
    klog_printf("memory: cannot allocate %zu KB from the %s heap (in use: kernel %zu MB, app %zu MB; "
                "%u more failures not shown)", n >> 10, app ? "app" : "kernel", k_in_use >> 20, a_in_use >> 20,
                skipped);
    skipped = 0;
}

// アプリ用のヒープを下へ incr（16 の倍数）だけ広げ、新しい下端を返す。カーネル用とぶつかるなら (void *)-1
void *memory_app_grow(size_t incr)
{
    if (incr > app_low - heap_brk)
        return (void *)-1;
    app_low -= incr;
    fit_hole(heap_brk, app_low);
    check_low();
    return (void *)app_low;
}

// picolibc の malloc から呼ばれる
void *sbrk(ptrdiff_t incr)
{
    uintptr_t old = heap_brk;

    if ((incr > 0 && (uintptr_t)incr > app_low - heap_brk) ||
        (incr < 0 && (uintptr_t)-incr > heap_brk - (uintptr_t)__heap_start)) {
        errno = ENOMEM;
        return (void *)-1;
    }
    heap_brk += incr;
    fit_hole(heap_brk, app_low);
    if (incr > 0)
        check_low();
    return (void *)old;
}
