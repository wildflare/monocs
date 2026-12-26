// プログラムの機械語と定数を置くメモリ（2026-12-26）
//
// RAM は、カーネルのコードのほかは実行禁止（PXN。os/arch/aarch64/mmu.c）。つないだプログラムの機械語は「実行できて
// 書けない塊」に、定数（文字列リテラル・const）は「書けない塊」に集める。塊は 2MB の倍数で、カーネル用のヒープから取って印だけを変える。ページ表は 2MB の
// ブロックのままなので、TLB を余分に使わない（4KB ごとに分けると、データの読み書きも遅くなりうる）。ブロックの
// 大きさ・番地・属性は変えず、許可だけを変えるので、ほかのコアが同じところを使っていても、いったん外さずに変えられる
// （ARM DDI 0487 D8.16 の break-before-make が要るのは、大きさ・出力アドレス・メモリの種類などを変えるとき）。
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
        char *to = *pp ? (*pp)->p : c->base + c->size;
        if ((size_t)(to - from) >= size) {
            *at = pp;
            return from;
        }
        if (!*pp)
            return nullptr;
        from = (*pp)->p + (*pp)->size;
    }
}

static void protect(const Chunk *c)
{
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

static Chunk *new_chunk(size_t size, enum exec_kind kind)
{
    size = (size + BLOCK - 1) & ~(BLOCK - 1);
    Chunk *c = malloc(sizeof *c);
    char *base = c ? memalign(BLOCK, size) : nullptr;
    if (!base) {
        free(c);
        return nullptr;
    }
    *c = (Chunk){.next = chunks, .kind = kind, .base = base, .size = size};
    protect(c);
    return chunks = c;
}

void *exec_alloc(size_t size, enum exec_kind kind, int owner)
{
    size = (size + PAGE - 1) & ~(PAGE - 1);
    if (!size || size >= MMU_RAM_END)
        return nullptr;
    char *p = nullptr;
    Piece **at = nullptr;
    klock_acquire(&lock);
    malloc_kernel_begin();      // アプリの間でも、カーネル用のヒープから
    Piece *n = malloc(sizeof *n);
    for (Chunk *c = chunks; n && c && !p; c = c->next)
        if (c->kind == kind)
            p = find_gap(c, size, &at);
    if (n && !p) {
        Chunk *c = new_chunk(size, kind);
        p = c ? find_gap(c, size, &at) : nullptr;
    }
    if (p) {
        *n = (Piece){.next = *at, .p = p, .size = size, .owner = owner};
        *at = n;
    } else {
        free(n);
    }
    malloc_kernel_end();
    klock_release(&lock);
    return p;
}

// want が NULL なら owner のものすべて、そうでなければ want だけを解放する。空になった塊は、ふつうのメモリに戻して返す
static void release(const void *want, int owner)
{
    klock_acquire(&lock);
    for (Chunk **cp = &chunks; *cp;) {
        Chunk *c = *cp;
        bool freed = false;
        for (Piece **pp = &c->pieces; *pp;) {
            Piece *n = *pp;
            if (want ? n->p == want : n->owner == owner) {
                *pp = n->next;
                free(n);
                freed = true;
            } else {
                pp = &n->next;
            }
        }
        if (freed && !c->pieces) {
            *cp = c->next;
            mmu_protect((uintptr_t)c->base, c->size, false, true);
            free(c->base);
            free(c);
        } else {
            cp = &c->next;
        }
    }
    klock_release(&lock);
}

void exec_free(void *p)
{
    if (p)
        release(p, 0);
}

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
