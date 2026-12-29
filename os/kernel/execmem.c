// プログラムの機械語と定数を置くメモリ（2026-12-26）
//
// RAM は、カーネルのコードのほかは実行禁止（PXN。os/arch/aarch64/mmu.c）。つないだプログラムの機械語は「実行できて
// 書けない塊」に、定数（文字列リテラル・const）は「書けない塊」に集める。塊は 2MB の倍数で、カーネル用のヒープから取って印だけを変える。ページ表は 2MB の
// ブロックのままなので、TLB を余分に使わない（4KB ごとに分けると、データの読み書きも遅くなりうる）。ブロックの
// 大きさ・番地・属性は変えず、許可だけを変えるので、ほかのコアが同じところを使っていても、いったん外さずに変えられる
// （ARM DDI 0487 D8.16 の break-before-make が要るのは、大きさ・出力アドレス・メモリの種類などを変えるとき）。
// プログラムの変数（.data・.bss）は「変数の塊」に集める（サービスのものは除く）。OS のヒープから離し、前後に無効な
// ページをはさむので、配列をはみ出して書くと、OS のデータやほかのプログラムに当たる前に例外になる（終わりの端数の
// 最大 4095 バイトは気づけない）。ここだけは 4KB のページに分ける。64KB 以上のものは 64KB の境界に置き、contiguous の
// 印で TLB の項目を減らす
// 書くとき（つなぐ・run -d の BRK）は、exec_write_begin 〜 end の間だけ、すべての塊を書けるようにする（ほかの
// プログラムのものも、その間だけは書ける）

#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include "execmem.h"
#include "lock.h"
#include "memory.h"
#include "mmu.h"
#include "svc.h"
#include "../libc/heap.h"

#define BLOCK   MMU_EXEC_BLOCK      // 2MB
#define PAGE    4096UL
#define GROUP   (16 * PAGE)             // contiguous の印の単位

typedef struct Piece {      // 配ったもの（塊の中で番地の順）
    struct Piece *next;
    char *p;
    size_t size;
    int owner;
} Piece;

typedef struct Chunk {      // 塊
    struct Chunk *next;
    enum exec_kind kind;
    char *base;
    size_t size;
    uint64_t *tables;       // EXEC_DATA: 4KB のページの表（ブロックごとに 512 個）
    Piece *pieces;
} Chunk;

static Chunk *chunks;
static struct klock lock;
static int writers;         // exec_write_begin の深さ
static uint8_t marked[MMU_RAM_END / BLOCK];     // exec_mark: 1 = アプリ、2 = サービス（終わっても戻さない）

// 塊 c の中で size の空きを探し、入れる場所（前の Piece の next）と番地を返す
static char *find_gap(Chunk *c, size_t size, Piece ***at)
{
    char *from = c->base;
    Piece **pp = &c->pieces;
    for (;; pp = &(*pp)->next) {
        char *to = *pp ? (*pp)->p : c->base + c->size, *p = from;
        if (c->kind == EXEC_DATA) {     // 前後に 1 ページずつ空ける
            uintptr_t align = size >= GROUP ? GROUP : PAGE;
            p = (char *)(((uintptr_t)from + PAGE + align - 1) & ~(align - 1));
            to -= PAGE;
        }
        if (to >= p && (size_t)(to - p) >= size) {
            *at = pp;
            return p;
        }
        if (!*pp)
            return nullptr;
        from = (*pp)->p + (*pp)->size;
    }
}

static void protect(const Chunk *c)
{
    if (c->kind == EXEC_DATA)
        return;
    mmu_protect((uintptr_t)c->base, c->size, c->kind == EXEC_CODE, writers > 0);
}

static void set_writers(int d)
{
    klock_acquire(&lock);
    bool was = writers > 0;
    writers += d;
    if (was != (writers > 0))
        for (Chunk *c = chunks; c; c = c->next)
            protect(c);
    klock_release(&lock);
}

void exec_write_begin(void) { set_writers(1); }
void exec_write_end(void) { set_writers(-1); }

// 塊のメモリを取る。lock の外で呼ぶ: 足りなければキャッシュを捨てて取り直す（malloc_reclaim は、ロックを持っていると断る。
// 2026-12-30。前は lock の中で取っていて、大きなコンパイルの後に、大きな配列を持つプログラムを始められなかった）。
// below が NULL でなければ、それより低い番地に取れたときだけ作る
static Chunk *new_chunk(size_t size, enum exec_kind kind, const char *below)
{
    if (kind == EXEC_DATA)
        size += GROUP + PAGE;       // 前後の空きと境界合わせ
    size = (size + BLOCK - 1) & ~(BLOCK - 1);
    Chunk *c = malloc(sizeof *c);
    char *base = c ? memalign(BLOCK, size) : nullptr;
    if (below && base > below) {
        free(base);
        base = nullptr;
    }
    uint64_t *tables = base && kind == EXEC_DATA ? memalign(PAGE, size / BLOCK * PAGE) : nullptr;
    if (!base || (kind == EXEC_DATA && !tables)) {
        free(base);
        free(c);
        return nullptr;
    }
    *c = (Chunk){.kind = kind, .base = base, .size = size, .tables = tables};
    return c;
}

// 取った塊を一覧に入れ、許可を変える（lock の中で）
static void add_chunk(Chunk *c)
{
    c->next = chunks;
    chunks = c;
    protect(c);
    for (size_t b = 0; c->tables && b < c->size / BLOCK; b++)
        mmu_split_block((uintptr_t)c->base + b * BLOCK, c->tables + b * 512);
}

// size の空きのある塊のうち、いちばん低いものから（lock の中で）。なければ NULL
static char *lowest_gap(size_t size, enum exec_kind kind, Chunk **in, Piece ***at)
{
    char *p = nullptr;
    for (Chunk *c = chunks; c; c = c->next) {
        Piece **gap;
        char *q = c->kind == kind && (!p || c->base < (*in)->base) ? find_gap(c, size, &gap) : nullptr;
        if (q) {
            *in = c;
            p = q;
            *at = gap;
        }
    }
    return p;
}

// 空きのある塊 c が、使っている量のわりに高い番地にあるか（大きなコンパイルの直後に作った塊）。その余りに入れると、動いて
// いる間は塊ごと残って、ヒープを縮められない（reclaim.c）
static bool too_high(const Chunk *c)
{
    size_t arena, in_use, a, b;
    malloc_heap_info(&arena, &in_use, &a, &b);
    return (uintptr_t)c->base > memory_heap_start() + 2 * in_use;
}

void *exec_alloc(size_t size, enum exec_kind kind, int owner)
{
    size = (size + PAGE - 1) & ~(PAGE - 1);
    if (!size || size >= MMU_RAM_END)
        return nullptr;
    Chunk *in = nullptr;
    Piece **at = nullptr;
    malloc_kernel_begin();      // アプリの間でも、カーネル用のヒープから
    malloc_low_begin();
    Piece *n = malloc(sizeof *n);
    klock_acquire(&lock);
    char *p = n ? lowest_gap(size, kind, &in, &at) : nullptr;
    if (n && (!p || too_high(in))) {
        const char *below = p ? in->base : nullptr;
        klock_release(&lock);
        Chunk *c = new_chunk(size, kind, below);
        klock_acquire(&lock);
        if (c) {
            add_chunk(c);
            p = find_gap(c, size, &at);
        } else {
            p = lowest_gap(size, kind, &in, &at);   // 離していた間に、ほかのコアが変えたかもしれない
        }
    }
    if (p) {
        if (kind == EXEC_DATA)
            mmu_set_pages((uintptr_t)p, size, true);
        *n = (Piece){.next = *at, .p = p, .size = size, .owner = owner};
        *at = n;
    }
    klock_release(&lock);
    if (!p)
        free(n);
    malloc_low_end();
    malloc_kernel_end();
    return p;
}

// want が NULL なら owner のものすべて、そうでなければ want だけを解放する（あったら true）。空になった塊は、ふつうのメモリに戻して返す
static bool release(const void *want, int owner)
{
    bool any = false;
    klock_acquire(&lock);
    for (Chunk **cp = &chunks; *cp;) {
        Chunk *c = *cp;
        bool freed = false;
        for (Piece **pp = &c->pieces; *pp;) {
            Piece *n = *pp;
            if (want ? n->p == want : n->owner == owner) {
                *pp = n->next;
                if (c->kind == EXEC_DATA)
                    mmu_set_pages((uintptr_t)n->p, n->size, false);
                free(n);
                any = freed = true;
            } else {
                pp = &n->next;
            }
        }
        if (freed && !c->pieces) {
            *cp = c->next;
            for (size_t b = 0; c->tables && b < c->size / BLOCK; b++)
                mmu_join_block((uintptr_t)c->base + b * BLOCK);
            if (!c->tables)
                mmu_protect((uintptr_t)c->base, c->size, false, true);
            free(c->tables);
            free(c->base);
            free(c);
        } else {
            cp = &c->next;
        }
    }
    klock_release(&lock);
    return any;
}

bool exec_free(void *p) { return p && release(p, 0); }

void exec_free_owner(int owner) { release(nullptr, owner); }

static bool in_chunk(uintptr_t a)
{
    for (Chunk *c = chunks; c; c = c->next)
        if (a - (uintptr_t)c->base < c->size)
            return true;
    return false;
}

bool exec_mark(void *p, size_t size)
{
    uintptr_t a = (uintptr_t)p;
    if (!size || a < memory_heap_start() || a >= memory_heap_end() || size > memory_heap_end() - a)
        return false;
    klock_acquire(&lock);
    for (uintptr_t b = a / BLOCK; b <= (a + size - 1) / BLOCK; b++) {
        marked[b] |= svc_owner() > 0 ? 2 : 1;
        if (!in_chunk(b * BLOCK))
            mmu_protect(b * BLOCK, BLOCK, true, true);
    }
    klock_release(&lock);
    return true;
}

void exec_unmark(void)
{
    klock_acquire(&lock);
    for (uintptr_t b = 0; b < sizeof marked; b++)
        if (marked[b] & 1) {
            marked[b] &= ~1;
            if (!marked[b] && !in_chunk(b * BLOCK))
                mmu_protect(b * BLOCK, BLOCK, false, true);
        }
    klock_release(&lock);
}
