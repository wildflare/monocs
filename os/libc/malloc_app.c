// アプリ用のヒープの始めと終わり（heap.h）と、メモリの統計（mem・top・mallinfo）。確保と解放は malloc.c

#include "malloc_int.h"

bool malloc_app_on;
saved_heap_t malloc_saved[APP_NEST_MAX];
int malloc_nest, malloc_user_nest;
_Thread_local int malloc_kernel_depth, malloc_low;
static size_t last_app_arena, last_app_leaked;  // 最後に捨てたアプリ用のヒープの大きさと、free されなかった量

// mem: 使用中の量のいちばん多かったとき（カーネル用、アプリ用、合計）。reset なら今の量に戻す
void malloc_peak(size_t *k_peak, size_t *a_peak, size_t *total, bool reset)
{
    malloc_lock();
    if (reset) {
        malloc_kheap.peak = malloc_kheap.in_use;
        malloc_aheap.peak = malloc_aheap.in_use;
        malloc_peak_total = malloc_kheap.in_use + malloc_aheap.in_use;
    }
    *k_peak = malloc_kheap.peak;
    *a_peak = malloc_aheap.peak;
    *total = malloc_peak_total;
    malloc_unlock();
}

// top（os/kernel/sysstat.c）: カーネル用・アプリ用のヒープの大きさと使っている量
void malloc_heap_info(size_t *k_arena, size_t *k_in_use, size_t *a_arena, size_t *a_in_use)
{
    malloc_lock();
    *k_arena = malloc_kheap.arena;
    *k_in_use = malloc_kheap.in_use;
    *a_arena = malloc_aheap.arena;
    *a_in_use = malloc_aheap.in_use;
    malloc_unlock();
}

struct mallinfo mallinfo(void)
{
    malloc_lock();
    struct mallinfo mi = {0};
    mi.arena = malloc_kheap.arena + malloc_aheap.arena;
    mi.uordblks = malloc_kheap.in_use + malloc_aheap.in_use;
    mi.fordblks = mi.arena - mi.uordblks;
    malloc_unlock();
    return mi;
}

// カーネル用のヒープの終わりの空き（コンパイルのゾーンなど、使い終わった大きなもの）を sbrk で返し、
// アプリ用のヒープが使えるようにする。途中の空きは返せない
#define TRIM_MIN    (1024 * 1024)

static void trim_kernel(void)
{
    block_t *s = malloc_kheap.sentinel;
    if (!s || !(s->size & F_PREV_FREE))
        return;
    block_t *b = prev_phys(s);
    uintptr_t brk = memory_heap_brk();
    uintptr_t new_brk = (uintptr_t)b + HDR;     // b を新しい番兵にする
    if (brk - new_brk < TRIM_MIN)
        return;
    malloc_remove_free(&malloc_kheap, b);
    b->size = 0 | (b->size & F_PREV_FREE);      // 使用中で大きさ 0（前は空きではない。空きはつながっている）
    malloc_kheap.sentinel = b;
    malloc_kheap.arena -= brk - new_brk;
    sbrk(-(ptrdiff_t)(brk - new_brk));
}

void malloc_trim_kernel(void)
{
    malloc_lock();
    trim_kernel();
    malloc_unlock();
}

size_t malloc_room(void)
{
    malloc_lock();
    size_t room = memory_app_low() - memory_heap_brk() + malloc_kheap.arena - malloc_kheap.in_use + malloc_aheap.arena - malloc_aheap.in_use;
    malloc_unlock();
    return room;
}

bool malloc_app_begin(bool user_outer)
{
    malloc_lock();
    if (malloc_app_on || malloc_nest > 0) {
        // 入れ子: 外側のアプリのヒープを退避して、空のヒープから始める（system() はカーネル用で確保しているので、
        // ここに来るとき malloc_kernel_depth は 0 でない）
        uintptr_t low = memory_app_low(), top = memory_app_top();     // 外側のアプリの領域
        if (malloc_nest == APP_NEST_MAX || !memory_app_push()) {
            malloc_unlock();
            return false;
        }
        malloc_saved[malloc_nest].heap = malloc_aheap;
        malloc_saved[malloc_nest].low = low;
        malloc_saved[malloc_nest].top = top;
        malloc_saved[malloc_nest].app_on = malloc_app_on;
        malloc_saved[malloc_nest].kernel_depth = malloc_kernel_depth;
        malloc_nest++;
        malloc_aheap = (heap_t){.app = true};
        if (user_outer)
            trim_kernel();
    } else {
        trim_kernel();
    }
    if (user_outer)
        malloc_park_free(&malloc_kheap);
    malloc_user_nest = user_outer ? malloc_nest : -1;
    malloc_kernel_depth = 0;
    malloc_app_on = true;
    malloc_unlock();
    return true;
}

bool malloc_is_app(void *p)
{
    if ((uintptr_t)p >= memory_app_low() && (uintptr_t)p < (uintptr_t)memory_app_top())
        return true;
    // カーネル用のヒープから取ったアプリのもの
    return malloc_nest == malloc_user_nest && p > (void *)malloc_kheap.first && p < (void *)malloc_kheap.sentinel && (from_payload(p)->size & F_APP);
}

void malloc_app_stop(void)
{
    malloc_lock();
    malloc_app_on = false;
    malloc_kernel_depth = malloc_low = 0;
    malloc_unlock();
}

size_t malloc_app_discard(void)
{
    malloc_lock();
    // カーネル用のヒープに取ったアプリのもの（F_APP）で、まだ解放されていないもの
    // 貸していなければ（ふだん）探さない: 塊は数千〜数万あり、コマンド 1 つの起動の半分以上がここだった（2026-12-28）
    size_t in_kernel = 0;
    bool look = malloc_lent && malloc_nest == malloc_user_nest;
    if (look)
        malloc_lent = false;
    for (block_t *b = look ? malloc_kheap.first : nullptr; b && bsize(b); ) {
        block_t *next = next_phys(b);
        if ((b->size & (F_APP | F_FREE)) == F_APP) {
            // 解放すると前後の空きとつながる。次に調べるのは、つながったブロックのすぐ後
            block_t *after = (next->size & F_FREE) ? next_phys(next) : next;
            in_kernel += bsize(b);
            lock_pool_forget(b, next);
            malloc_free_locked(&malloc_kheap, payload(b));
            next = after;
        }
        b = next;
    }
    size_t leaked = malloc_aheap.in_use + in_kernel;
    last_app_arena = malloc_aheap.arena + in_kernel;
    last_app_leaked = leaked;
    uintptr_t low = memory_app_low();
    lock_pool_forget((void *)low, (void *)memory_app_top());    // 閉じなかった FILE のロック（os/kernel/lock.c）
    memset((void *)low, 0, memory_app_top() - low);  // 捨てたものを使うと気づけるように塗りつぶす（上の説明）
    malloc_aheap = (heap_t){.app = true};
    memory_app_reset();
    if (malloc_nest > 0) {     // 入れ子の子が終わった: 外側のアプリに戻す
        malloc_nest--;
        malloc_aheap = malloc_saved[malloc_nest].heap;
        malloc_app_on = malloc_saved[malloc_nest].app_on;
        malloc_kernel_depth = malloc_saved[malloc_nest].kernel_depth;
        memory_app_pop();
    }
    malloc_unlock();
    return leaked;
}

void malloc_kernel_begin(void)
{
    malloc_kernel_depth++;
}

void malloc_kernel_end(void)
{
    if (malloc_kernel_depth > 0)
        malloc_kernel_depth--;
}

void malloc_low_begin(void) { malloc_low++; }
void malloc_low_end(void) { malloc_low--; }

void malloc_kernel_reset(void)
{
    malloc_low = 0;
    malloc_kernel_depth = 0;
}

void malloc_last_app(size_t *arena, size_t *leaked)
{
    malloc_lock();
    *arena = last_app_arena;
    *leaked = last_app_leaked;
    malloc_unlock();
}

void malloc_stats(void)
{
    struct mallinfo mi = mallinfo();
    fprintf(stderr, "max system bytes = %10zu\n", mi.arena);
    fprintf(stderr, "system bytes     = %10zu\n", mi.arena);
    fprintf(stderr, "in use bytes     = %10zu\n", mi.uordblks);
}

int mallopt(int param, int value)
{
    (void)param;
    (void)value;
    return 0;
}
