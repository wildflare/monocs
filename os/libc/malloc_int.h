// malloc.c（確保と解放）と malloc_app.c（アプリ用のヒープ・統計）の中だけの宣言。作りの説明は malloc.c の頭

#pragma once
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef MALLOC_TEST     // tools/picolibc/test_malloc.c（Linux）では、ロックを自分で用意する
#include <sys/lock.h>
#endif
#include <unistd.h>

void *sbrk(ptrdiff_t incr);    // os/kernel/memory.c
#ifndef MALLOC_TEST
#include "heap.h"
#include "../kernel/memory.h"
#include "../kernel/lock.h"
#endif

#define ALIGN           16
#define HDR             16                  // 見出しの大きさ
#define MIN_BLOCK       32                  // 見出しと、空きリストの前後
#define F_FREE          1UL
#define F_PREV_FREE     2UL
#define F_APP           4UL                 // カーネル用のヒープにある、アプリのもの（alloc_any。アプリの終わりに解放）
#define F_PARK          8UL                 // 空きのブロックで、中の 2MB の区切りを無効にしてある（malloc_park_free）
#define SIZE_MASK       (~(size_t)15)

#define SL_LOG2         5                   // 第 2 段の区分は 32
#define SL_COUNT        (1 << SL_LOG2)
#define FL_SHIFT        (SL_LOG2 + 4)       // これより小さい（512 バイト未満）は第 1 段 0 で 16 バイトきざみ
#define SMALL_BLOCK     (1UL << FL_SHIFT)
#define FL_COUNT        26                  // 2^(26 + 8) まで（実際の上限は RAM の大きさ）

typedef struct block {
    size_t prev_size;
    size_t size;
    struct block *next_free, *prev_free;    // 空きのときだけ
} block_t;

typedef struct heap {
    uint32_t fl_map;
    uint32_t sl_map[FL_COUNT];
    block_t *heads[FL_COUNT][SL_COUNT];
    block_t *sentinel;                      // 今の領域の終わりの番兵（広げるときに使う）
    block_t *first;                         // 最初のブロック（カーネル用。アプリの終わりに F_APP を探す）
    size_t arena, in_use;                   // 広げた量、使用中の量（見出しを含む）
    size_t peak;                            // 使用中の量のいちばん多かったとき（mem。malloc_peak_reset で今に）
    bool app;                               // アプリ用（上から下へ広げる）
} heap_t;

// 入れ子のアプリ（アプリの中から system() で動かしたもの）: 外側のアプリのヒープと状態を退避して、子は親の
// 領域のすぐ下に自分の領域を作る（os/kernel/memory.c の memory_app_push）。子が終わったら子の領域だけを捨てて、
// 外側のものを戻す。子の間に外側のもの（番地が退避した領域の中）を free したら、そのヒープへ返す
#define APP_NEST_MAX 8
typedef struct {
    heap_t heap;
    uintptr_t low, top;                     // その領域 [low, top)（子の間は広がらない）
    bool app_on;
    int kernel_depth;
} saved_heap_t;

// ---- malloc.c ----
extern heap_t malloc_kheap, malloc_aheap;   // カーネル用・アプリ用
extern bool malloc_lent;                    // 今のアプリに、カーネル用の空きを貸した（F_APP のものがありうる）
extern size_t malloc_peak_total;            // カーネル用とアプリ用の使用中の合計の、いちばん多かったとき
void malloc_remove_free(heap_t *h, block_t *b);     // 空きのブロックをリストから外す
void malloc_free_locked(heap_t *h, void *p);
void malloc_park_free(heap_t *h);           // 大きな空きの中を無効にする（アプリの始め。使うときに戻る）

// ---- malloc_app.c ----
extern bool malloc_app_on;                  // アプリの実行中（確保をアプリ用から取る）
extern saved_heap_t malloc_saved[APP_NEST_MAX];
extern _Thread_local int malloc_low;        // カーネル用は低い番地から取る（malloc_low_begin）
extern int malloc_nest;                     // 入れ子の深さ
// 人から見て外側のアプリの入れ子の段（2026-12-15）: シェル /usr/bin/sh が動かすプログラムは、シェルの中の入れ子
// だが、前の外側のアプリと同じく、始めにカーネル用の終わりの空きを返し（trim_kernel）、足りなければカーネル用の
// 空きからも取る（alloc_any の F_APP。終わったら解放する）。シェル（とその外）は取らない（-1）。そういうアプリは
// 同時に 1 つだけ（その外はシェルだけなので）
extern int malloc_user_nest;
extern _Thread_local int malloc_kernel_depth;   // このコアの malloc_kernel_begin の深さ

static inline void malloc_lock(void) { __retarget_lock_acquire_recursive(&__lock___libc_recursive_mutex); }
static inline void malloc_unlock(void) { __retarget_lock_release_recursive(&__lock___libc_recursive_mutex); }

static inline size_t bsize(const block_t *b) { return b->size & SIZE_MASK; }
static inline block_t *next_phys(block_t *b) { return (block_t *)((char *)b + bsize(b)); }
static inline block_t *prev_phys(block_t *b) { return (block_t *)((char *)b - b->prev_size); }
static inline void *payload(block_t *b) { return (char *)b + HDR; }
static inline block_t *from_payload(void *p) { return (block_t *)((char *)p - HDR); }
