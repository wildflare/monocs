// メモリが足りないとき、なくても困らないもの（キャッシュ）を捨てて、ヒープを縮める（Linux のページキャッシュと同じ考え。
// 2026-12-27）。大きなコンパイルの一時的なメモリの間に、長く残るキャッシュがはさまると、カーネル用のヒープは終わりから
// しか縮められないので、空きが 200MB あってもアプリが 64MB を取れないことがあった。足りている間は何もしない

#include <stddef.h>
#include "../libc/heap.h"
#include "klog.h"
#include "lock.h"
#include "memory.h"
#include "cpu.h"
#include "../fs/vfs.h"

// os/slimcc（cache.h はコンパイラのヘッダーを読むので宣言だけ）
size_t image_cache_size(void);
void image_cache_drop(void);
void dep_forget_all(void);

// need バイトの確保に失敗した（os/libc/malloc.c から。malloc のロックの外）。何か捨てたら true（もう一度試す）
bool malloc_reclaim(size_t need)
{
    if (lock_depth(cpu_id()) > 0)
        return false;       // OS のロックを持っている（捨てるのに要るロックと、順番が逆になりうる）
    struct vfs_cache_info ci;
    vfs_cache_info(&ci);
    size_t caches = ci.bytes + ci.blocks + image_cache_size();
    if (!caches || need > malloc_room() + caches)
        return false;       // 捨てても足りない（とても大きな確保を試しただけなら、キャッシュを残す）
    abort_defer_begin();    // 途中で止められたり、同じコアのほかのスレッドに替わったりしないように
    image_cache_drop();
    vfs_cache_drop();
    dep_forget_all();
    malloc_trim_kernel();
    abort_defer_end();
    klog_printf("memory: dropped %zu MB of caches to allocate %zu KB; %zu MB is free in total (maybe not in one piece)",
                caches >> 20, need >> 10, malloc_room() >> 20);
    return true;
}
