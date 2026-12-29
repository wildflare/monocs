// メモリが足りないとき、なくても困らないもの（キャッシュ）を捨てて、ヒープを縮める（Linux のページキャッシュと同じ考え。
// 2026-12-27）。大きなコンパイルの一時的なメモリの間に、長く残るキャッシュがはさまると、カーネル用のヒープは終わりから
// しか縮められないので、空きが 200MB あってもアプリが 64MB を取れないことがあった。足りている間は何もしない

#include <stddef.h>
#include "../libc/heap.h"
#include "klog.h"
#include "lock.h"
#include "memory.h"
#include "../fs/vfs.h"

// os/slimcc（cache.h はコンパイラのヘッダーを読むので宣言だけ）
size_t image_cache_size(void);
void image_cache_drop(void);
void dep_forget_all(void);

// 捨てて縮める。もう一度試す価値があれば true
static bool reclaim(size_t need)
{
    struct vfs_cache_info ci;
    vfs_cache_info(&ci);
    size_t caches = ci.bytes + ci.blocks + image_cache_size();
    if (!caches)
        return need <= malloc_room();   // ほかのコアが先に捨てた
    if (need > malloc_room() + caches)
        return false;       // 捨てても足りない（とても大きな確保を試しただけなら、キャッシュを残す）
    image_cache_drop();
    vfs_cache_drop();
    dep_forget_all();
    malloc_trim_kernel();
    klog_printf("memory: dropped %zu MB of caches to allocate %zu KB; %zu MB is free in total (maybe not in one piece)",
                caches >> 20, need >> 10, malloc_room() >> 20);
    return true;
}

// need バイトの確保に失敗した（os/libc/malloc.c から。malloc のロックの外）。true なら、もう一度試す
bool malloc_reclaim(size_t need)
{
    static struct klock one = KLOCK_INIT;   // 同時に足りなくなったコアは、先の人が捨て終わるのを待つ
    if (lock_held())
        return false;       // OS のロックを持っている（捨てるのに要るロックと、順番が逆になりうる）。コンパイルの間は中断を
                            // 後回しにしているだけなので、捨ててよい（2026-12-29。前は断っていて、キャッシュが 100MB
                            // 以上あるのに、大きなソースのコンパイルが out of memory になった）
    klock_acquire(&one);
    bool again = reclaim(need);
    klock_release(&one);
    return again;
}
