// メモリの確保（malloc・free など）: TLSF（Two-Level Segregated Fit）で picolibc の malloc を置き換える。
// picolibc の malloc（nano-malloc）は空き領域を 1 本のリストで先頭からたどるので、空き領域が増えると遅い
// （実機で 1 回 約 23µs、picolibc のビルドの後は約 89µs。同じ起動のまま picolibc をビルドし直すと 49 → 120 秒）。
// TLSF は空き領域を大きさで 2 段に分けたリストに置き、ビットマップで O(1) で見つける。
// 出典: M. Masmano, I. Ripoll, A. Crespo, J. Real, "TLSF: a New Dynamic Memory Allocator for Real-Time
//       Systems", ECRTS 2004。大きさの区分（第 1 段は 2 の累乗、第 2 段はそれを 32 に等分）はこの論文による。
// os/libc/ldtoa.c と同じく、カーネルで定義して picolibc の同名の関数より先にリンクする（third_party は無改造）。
// picolibc の malloc の関数はすべてここで定義する（libc.a の malloc のメンバーを引き込まないように）。
//
// ブロック: 16 バイトの見出し { prev_size, size } と本体。size はブロック全体の大きさ（16 の倍数）で、
// 下位のビットに「このブロックは空き」「前のブロックは空き」を持つ。前が空きのときだけ prev_size が有効
// （空きになったブロックが、次のブロックの prev_size に自分の大きさを書く。境界タグ）。
// 空きのブロックは本体に空きリストの前後を持つ（最小 32 バイト）。領域の終わりには大きさ 0 の番兵を置く。
// ロックは picolibc の malloc と同じ __lock___libc_recursive_mutex（例外で止まったときの解放、
// Ctrl-C の後回しも同じになる。os/kernel/lock.c）。
//
// ヒープは 2 つ（2026-11-12）: カーネル用（ヒープの領域の下から上へ sbrk で広げる）と、アプリ用（上から下へ
// memory_app_grow で広げる。os/kernel/memory.c）。アプリの実行中（malloc_app_begin〜malloc_app_stop）の確保は
// アプリ用から取り、アプリが終わったら malloc_app_discard で丸ごと捨てる（free しなかったメモリも戻る）。
// 捨てた領域は 0 で塗りつぶす。カーネルが捨てたメモリの中のポインタを使うと、NULL（0 番地のページは無効。
// os/arch/aarch64/mmu.c）を参照して例外になるので気づける。0 なのは、C ライブラリの memset が 0 のときだけ
// DC ZVA（キャッシュラインをまとめて 0 にする命令）を使い、速いため（実機で 0xA5 のときの約 0.9ms/MB から）。
//   - どちらのヒープのものかは番地で決める（アプリ用の領域の中か）。解放・realloc は元のヒープで行う。
//   - アプリの実行中でも、アプリが終わった後まで残すもの（VFS のファイルのキャッシュ、アプリから呼んだ
//     コンパイラ）は malloc_kernel_begin〜malloc_kernel_end の間に確保して、カーネル用から取る（コアごと）。
//   - サービス（コア 3）はいつもカーネル用（os/kernel/svc.c の runner が malloc_kernel_begin を呼ぶ）。
//   - アプリを始めるとき、カーネル用の終わりの空きを sbrk で返す（trim_kernel）。途中の空きは返せないので、
//     アプリ用が足りなくなったら、カーネル用の空きからも取る（alloc_any。この分は捨てられない）。
// ここは確保と解放。アプリの始めと終わり・統計は malloc_app.c

#include "malloc_int.h"

#define GROW_MIN        (1024 * 1024)       // sbrk で一度に広げる最小の量

heap_t malloc_kheap, malloc_aheap = {.app = true};
size_t malloc_peak_total;
bool malloc_lent;

static inline void note_use(heap_t *h)
{
    if (h->in_use > h->peak)
        h->peak = h->in_use;
    size_t t = malloc_kheap.in_use + malloc_aheap.in_use;
    if (t > malloc_peak_total)
        malloc_peak_total = t;
}

// 確保できなかった（領域を広げられなかった）ときに呼ぶ（カーネルが定義すれば。os/kernel/memory.c が dmesg に書く。
// Linux の試験 tools/picolibc/test_malloc.c では定義しない）
__attribute__((weak)) bool malloc_reclaim(size_t need);      // os/kernel/reclaim.c
__attribute__((weak)) void malloc_out_of_memory(size_t n, bool app, size_t k_in_use, size_t a_in_use);

// 確保に使うヒープ
static heap_t *current(void)
{
    return malloc_app_on && malloc_kernel_depth == 0 ? &malloc_aheap : &malloc_kheap;
}

// p を確保したヒープ（番地で決める）
static heap_t *heap_of(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (a >= memory_app_low() && a < memory_app_top())
        return &malloc_aheap;
    for (int i = malloc_nest - 1; i >= 0; i--)
        if (a >= malloc_saved[i].low && a < malloc_saved[i].top)
            return &malloc_saved[i].heap;
    return &malloc_kheap;
}

static int fls_size(size_t x) { return 63 - __builtin_clzl(x); }     // 最上位のビットの位置（x > 0）

static void mapping(size_t size, int *fl, int *sl)
{
    if (size < SMALL_BLOCK) {
        *fl = 0;
        *sl = (int)(size / (SMALL_BLOCK / SL_COUNT));
    } else {
        int f = fls_size(size);
        *sl = (int)((size >> (f - SL_LOG2)) ^ SL_COUNT);
        *fl = f - FL_SHIFT + 1;
    }
}

// ---- 大きな空きの中を無効にする（2026-12-26） ----
// カーネル用のヒープは、終わりのほうに小さなものが残ると縮められず、大きなコンパイルの後は 200MB ほどが空きのまま残る。
// アプリの間はそこを無効にして、でたらめな番地への読み書きが止まるようにする（os/kernel/memory.c の、ヒープの間の
// 無効と同じ考え）。見出しと空きリストの前後は、無効にする 2MB の区切りの外にある。使う（リストから外す・切り取る・
// つなげる）ときに有効に戻す
__attribute__((weak)) void memory_park(uintptr_t from, uintptr_t to, bool on);  // os/kernel/memory.c（Linux の試験にはない）
#define PARK_UNIT   (2UL << 20)
#define PARK_MIN    (4UL << 20)

static void park(block_t *b, bool on)
{
    uintptr_t from = ((uintptr_t)(b + 1) + PARK_UNIT - 1) & ~(PARK_UNIT - 1);
    uintptr_t to = ((uintptr_t)b + bsize(b)) & ~(PARK_UNIT - 1);
    if (from >= to)
        return;
    memory_park(from, to, on);
    b->size = on ? b->size | F_PARK : b->size & ~F_PARK;
}

static inline void unpark(block_t *b)
{
    if (b->size & F_PARK)
        park(b, false);
}

void malloc_park_free(heap_t *h)
{
    if (!memory_park)
        return;
    for (int fl = fls_size(PARK_MIN) - FL_SHIFT + 1; fl < FL_COUNT; fl++)
        for (int sl = 0; sl < SL_COUNT; sl++)
            for (block_t *b = h->heads[fl][sl]; b; b = b->next_free)
                if (!(b->size & F_PARK))
                    park(b, true);
}

static void list_remove(heap_t *h, block_t *b, int fl, int sl)
{
    unpark(b);
    if (b->prev_free)
        b->prev_free->next_free = b->next_free;
    else
        h->heads[fl][sl] = b->next_free;
    if (b->next_free)
        b->next_free->prev_free = b->prev_free;
    if (!h->heads[fl][sl]) {
        h->sl_map[fl] &= ~(1U << sl);
        if (!h->sl_map[fl])
            h->fl_map &= ~(1U << fl);
    }
}

static void list_insert(heap_t *h, block_t *b)
{
    int fl, sl;
    mapping(bsize(b), &fl, &sl);
    b->prev_free = nullptr;
    b->next_free = h->heads[fl][sl];
    if (b->next_free)
        b->next_free->prev_free = b;
    h->heads[fl][sl] = b;
    h->fl_map |= 1U << fl;
    h->sl_map[fl] |= 1U << sl;
}

void malloc_remove_free(heap_t *h, block_t *b)
{
    int fl, sl;
    mapping(bsize(b), &fl, &sl);
    list_remove(h, b, fl, sl);
}

// 解放の近道（2026-12-23。make_free から）: 隣の片方だけが空きのとき、つなげても同じ区分のまま、しかもその空きがリストの頭にあるなら、
// リストから外して入れ直さずに、その場で広げる（続けて解放するとき、ほとんどがこれ）。できあがるリストは同じ。n は b の次、
// size は b の大きさ、prev は空いているのが前か
static bool merge(heap_t *h, block_t *b, block_t *n, size_t size, bool prev)
{
    block_t *f = prev ? prev_phys(b) : n;   // 空いている隣
    size_t old = bsize(f), total = old + size;
    if (f->prev_free || old < SMALL_BLOCK)
        return false;
    unpark(f);
    int k = fls_size(old) - SL_LOG2;
    if (old >> k != total >> k)
        return false;                       // 区分が変わる
    if (prev) {
        f->size = total | F_FREE;           // 空きのすぐ前は使用中（空きは続かない）
        n->size |= F_PREV_FREE;
        n->prev_size = total;
        return true;
    }
    block_t *next = f->next_free;           // 頭を b に替える
    b->size = total | F_FREE;
    b->prev_free = nullptr;
    b->next_free = next;
    if (next)
        next->prev_free = b;
    h->heads[(fls_size(old) - FL_SHIFT) + 1][(old >> k) ^ SL_COUNT] = b;
    next_phys(b)->prev_size = total;        // F_PREV_FREE は付いたまま
    return true;
}

// b を空きにする（隣の空きとつなげてから、リストに入れる）
static void make_free(heap_t *h, block_t *b)
{
    size_t size = bsize(b);
    block_t *n = (block_t *)((char *)b + size);
    bool prev = b->size & F_PREV_FREE, next = n->size & F_FREE;
    if (prev != next && merge(h, b, n, size, prev))
        return;
    if (prev) {
        block_t *p = prev_phys(b);
        malloc_remove_free(h, p);
        size += bsize(p);
        b = p;
    }
    if (next) {
        malloc_remove_free(h, n);
        size += bsize(n);
    }
    b->size = size | F_FREE | (b->size & F_PREV_FREE);
    n = next_phys(b);
    n->prev_size = size;
    n->size |= F_PREV_FREE;
    list_insert(h, b);
}

// 使用中のブロック b を size に切り詰め、余りを空きにする
static void split(heap_t *h, block_t *b, size_t size)
{
    size_t total = bsize(b);
    if (total - size < MIN_BLOCK)
        return;
    b->size = size | (b->size & F_PREV_FREE);
    block_t *rest = next_phys(b);
    rest->size = (total - size);    // 使用中として作ってから make_free（前は使用中）
    next_phys(rest)->size &= ~F_PREV_FREE;
    make_free(h, rest);
}

// 区分の中のどの空きブロックでも足りるように、size を次の区分の始めまで切り上げる（論文の mapping_search）
static size_t round_class(size_t size)
{
    return size >= SMALL_BLOCK ? size + (1UL << (fls_size(size) - SL_LOG2)) - 1 : size;
}

// size（見出しを含む）以上の空きブロックを取り出す。なければ nullptr
static block_t *find_free(heap_t *h, size_t size)
{
    int fl, sl;
    mapping(round_class(size), &fl, &sl);
    if (fl < FL_COUNT) {
        uint32_t m = h->sl_map[fl] & (~0U << sl);
        if (!m) {
            uint32_t f = fl + 1 < 32 ? h->fl_map & (~0U << (fl + 1)) : 0;
            if (f) {
                fl = __builtin_ctz(f);
                m = h->sl_map[fl];
            }
        }
        if (m) {
            sl = __builtin_ctz(m);
            block_t *b = h->heads[fl][sl];
            list_remove(h, b, fl, sl);
            return b;
        }
    }
    // 切り上げた区分より上に空きがない: size と同じ区分のリストを順に探す（足りるものがあるかもしれない）
    mapping(size, &fl, &sl);
    if (fl >= FL_COUNT)
        return nullptr;
    for (block_t *b = h->heads[fl][sl]; b; b = b->next_free)
        if (bsize(b) >= size) {
            list_remove(h, b, fl, sl);
            return b;
        }
    return nullptr;
}

// いちばん低い番地の空きを取り出す（malloc_low_begin の間。2026-12-27）: プログラムが動いている間ずっと残るもの（つないだ
// 結果）が、コンパイルの後の広い空きの上のほうに置かれると、ヒープを縮められない
static block_t *find_lowest(heap_t *h, size_t size)
{
    block_t *best = nullptr;
    int fl0, sl0;
    mapping(size, &fl0, &sl0);
    for (int fl = fl0; fl < FL_COUNT; fl++) {
        uint32_t m = h->sl_map[fl] & (fl == fl0 ? ~0U << sl0 : ~0U);
        for (; m; m &= m - 1)
            for (block_t *b = h->heads[fl][__builtin_ctz(m)]; b; b = b->next_free)
                if (bsize(b) >= size && (!best || b < best))
                    best = b;
    }
    if (best)
        malloc_remove_free(h, best);
    return best;
}

// 小さな確保の近道（2026-12-23）: ちょうどの区分に空きがなく、大きな空きの頭を切り取るとき、残りが同じ区分のままなら、
// リストから外して入れ直さずに、その場で残りにずらす（続けて確保するとき、ほとんどがこれ）。選ぶ空きは find_free と同じ。
// 使えなければ nullptr（ふつうの道へ）
static block_t *carve(heap_t *h, size_t size)
{
    if (size >= SMALL_BLOCK || h->sl_map[0] >> (size / ALIGN))
        return nullptr;
    uint32_t f = h->fl_map & ~1U;
    if (!f)
        return nullptr;
    int fl = __builtin_ctz(f), sl = __builtin_ctz(h->sl_map[fl]);
    block_t *b = h->heads[fl][sl];
    unpark(b);
    size_t left = bsize(b) - size;
    if (left < (size_t)(SL_COUNT + sl) << (fl - 1 + FL_SHIFT - SL_LOG2))   // この区分の始め（mapping の逆）
        return nullptr;
    block_t *rest = (block_t *)((char *)b + size), *next = b->next_free;
    rest->size = left | F_FREE;             // すぐ前（b）は使用中になる
    rest->prev_free = nullptr;
    rest->next_free = next;
    if (next)
        next->prev_free = rest;
    h->heads[fl][sl] = rest;
    next_phys(rest)->prev_size = left;      // F_PREV_FREE は付いたまま
    b->size = size | (b->size & F_PREV_FREE);
    return b;
}

// 領域を少なくとも size だけ広げる
static bool grow(heap_t *h, size_t size)
{
    // 切り上げた大きさの分を広げる（size ちょうどでは、find_free が切り上げた区分で探すので見つからない。
    // 1MB を少し超える確保（slimcc のゾーンの塊）で NULL を返していた）
    size_t incr = round_class(size) + MIN_BLOCK + HDR + ALIGN;
    if (incr < GROW_MIN)
        incr = GROW_MIN;
    incr = (incr + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    if (h->app) {
        // アプリ用は上から下へ: [p, p + incr) が今までの領域のすぐ下に足される（初めは領域の上端の下）
        char *p = memory_app_grow(incr);
        if (p == (char *)-1)
            return false;
        h->arena += incr;
        block_t *b = (block_t *)p;      // 上端も incr も 16 の倍数なので、そろっている
        if (!h->sentinel) {
            b->size = (incr - HDR) & SIZE_MASK;
            h->sentinel = next_phys(b);
            h->sentinel->size = 0;
        } else {
            b->size = incr;             // すぐ上は今までのいちばん下のブロック。make_free が空きならつなげる
        }
        make_free(h, b);
        return true;
    }
    char *p = sbrk((ptrdiff_t)incr);
    if (p == (char *)-1)
        return false;
    h->arena += incr;
    block_t *b;
    char *end = p + incr;
    if (h->sentinel && (char *)h->sentinel + HDR <= p && p - ((char *)h->sentinel + HDR) < ALIGN) {
        // 続きに広がった（境界合わせのすき間は 16 バイト未満）: 今の番兵を新しいブロックの見出しにする
        b = h->sentinel;
        b->size = ((size_t)(end - (char *)b - HDR) & SIZE_MASK) | (b->size & F_PREV_FREE);
    } else {
        // 新しい領域（sbrk の始めは 16 バイト境界とは限らないので、そろえる）
        char *start = (char *)(((uintptr_t)p + ALIGN - 1) & ~(uintptr_t)(ALIGN - 1));
        size_t usable = incr - (size_t)(start - p) - HDR;     // 番兵の分を除く
        usable &= SIZE_MASK;
        b = (block_t *)start;
        b->size = usable;
        if (!h->first)
            h->first = b;
    }
    h->sentinel = next_phys(b);
    h->sentinel->size = 0;     // 使用中で大きさ 0（ここでつながるのを止める）
    make_free(h, b);
    return true;
}

// 求められた大きさから、ブロックの大きさ（見出しを含む）へ
static bool block_size_for(size_t n, size_t *out)
{
    if (n > ((size_t)1 << 40))
        return false;
    size_t s = (n + HDR + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    *out = s < MIN_BLOCK ? MIN_BLOCK : s;
    return true;
}

static void *alloc_locked(heap_t *h, size_t n)
{
    size_t size;
    if (!block_size_for(n, &size))
        return nullptr;
    bool low = malloc_low && h == &malloc_kheap;
    block_t *b = low ? nullptr : carve(h, size);
    if (b) {
        h->in_use += size;
        note_use(h);
        return payload(b);
    }
    b = low ? find_lowest(h, size) : find_free(h, size);
    if (!b) {
        if (!grow(h, size))
            return nullptr;
        b = find_free(h, size);
        if (!b)
            return nullptr;
    }
    // 使用中にする
    b->size &= ~F_FREE;
    next_phys(b)->size &= ~F_PREV_FREE;
    split(h, b, size);
    h->in_use += bsize(b);
    note_use(h);
    return payload(b);
}

void malloc_free_locked(heap_t *h, void *p)
{
    block_t *b = from_payload(p);
    h->in_use -= bsize(b);
    make_free(h, b);
}

// 今のヒープから取る。アプリ用が足りなければ（カーネル用とぶつかった）、カーネル用の空きから取る
// （カーネル用の途中の空きは返せないので、アプリが使える量が前より減らないように）。カーネル用から取った
// ものには F_APP を付け、アプリが終わったら malloc_app_discard が解放する
static void *alloc_any(heap_t *h, size_t n)
{
    void *p = alloc_locked(h, n);
    if (!p && h == &malloc_aheap && malloc_nest == malloc_user_nest) {   // 入れ子の子は取らない（F_APP は外側のアプリの終わりにまとめて解放する）
        p = alloc_locked(&malloc_kheap, n);
        if (p)
            from_payload(p)->size |= F_APP, malloc_lent = true;
    }
    return p;
}

static void bad_free(void *p)
{
#ifdef MALLOC_TEST
    printf("free: invalid pointer %p\n", p);
#else
    fprintf(stderr, "free: invalid pointer %p (ignored)\n", p);
#endif
}

// ふつうの確保（malloc のロックの外から）。足りなければ、キャッシュを捨ててもう一度
static void *alloc(heap_t *h, size_t n)
{
    malloc_lock();
    void *p = alloc_any(h, n);
    malloc_unlock();
    if (!p && malloc_reclaim && malloc_reclaim(n)) {
        malloc_lock();
        p = alloc_any(h, n);
        malloc_unlock();
    }
    if (p)
        return p;
    if (malloc_out_of_memory) {
        malloc_lock();
        malloc_out_of_memory(n, h->app, malloc_kheap.in_use, malloc_aheap.in_use);
        malloc_unlock();
    }
    errno = ENOMEM;
    return nullptr;
}

void *malloc(size_t n)
{
    return alloc(current(), n);
}

void free(void *p)
{
    if (!p)
        return;
    malloc_lock();
    heap_t *h = heap_of(p);
    if (h == &malloc_kheap && (uintptr_t)p >= memory_heap_brk()) {
        // どちらのヒープの中でもない（捨てたアプリ用の領域のものなど）。つなぐとカーネル用が壊れるので無視する
        malloc_unlock();
        bad_free(p);
        return;
    }
    malloc_free_locked(h, p);
    malloc_unlock();
}

void cfree(void *p)
{
    free(p);
}

void *calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return nullptr;
    }
    size_t n = count * size;
    void *p = malloc(n);
    if (p)
        memset(p, 0, n);
    return p;
}

// 使用中のブロック b を size に縮める（余りを空きにする）。使用中の量も数え直す
static void shrink(heap_t *h, block_t *b, size_t size)
{
    size_t app_flag = b->size & F_APP;      // split で消えるので、付け直す
    h->in_use -= bsize(b);
    split(h, b, size);
    h->in_use += bsize(b);
    note_use(h);
    b->size |= app_flag;
}

void *realloc(void *p, size_t n)
{
    if (!p)
        return malloc(n);
    if (n == 0) {
        free(p);
        return nullptr;
    }
    size_t size;
    if (!block_size_for(n, &size)) {
        errno = ENOMEM;
        return nullptr;
    }
    malloc_lock();
    heap_t *h = heap_of(p);
    block_t *b = from_payload(p);
    size_t cur = bsize(b);
    size_t app_flag = b->size & F_APP;
    if (size <= cur) {          // 縮める: 余りを空きにする
        shrink(h, b, size);
        malloc_unlock();
        return p;
    }
    block_t *nb = next_phys(b);
    if ((nb->size & F_FREE) && cur + bsize(nb) >= size) {  // 後ろの空きを取り込んで広げる
        malloc_remove_free(h, nb);
        h->in_use += bsize(nb);
        b->size += bsize(nb);
        next_phys(b)->size &= ~F_PREV_FREE;
        shrink(h, b, size);
        malloc_unlock();
        return p;
    }
    malloc_unlock();
    void *q = alloc(app_flag ? &malloc_aheap : h, n);   // アプリのものは、動かしてもアプリのもの
    if (q) {
        memcpy(q, p, cur - HDR);
        free(p);
    }
    return q;
}

void *memalign(size_t align, size_t n)
{
    if (align <= ALIGN)
        return malloc(n);
    if (align & (align - 1)) {
        errno = EINVAL;
        return nullptr;
    }
    // 余分に取り、境界にそろった位置から始まるブロックを切り出す（前の余りは空きにする）
    if (n > SIZE_MAX - align - MIN_BLOCK) {
        errno = ENOMEM;
        return nullptr;
    }
    char *p = alloc(current(), n + align + MIN_BLOCK);
    if (!p)
        return nullptr;
    malloc_lock();
    heap_t *h = heap_of(p);
    block_t *b = from_payload(p);
    size_t app_flag = b->size & F_APP;
    uintptr_t a = ((uintptr_t)p + MIN_BLOCK + align - 1) & ~(uintptr_t)(align - 1);
    if ((uintptr_t)p % align == 0) {
        a = (uintptr_t)p;
    }
    if (a != (uintptr_t)p) {
        block_t *nb = from_payload((void *)a);
        size_t front = (size_t)((char *)nb - (char *)b);    // MIN_BLOCK 以上、16 の倍数
        size_t total = bsize(b);
        h->in_use -= total;
        nb->size = total - front;
        b->size = front | (b->size & F_PREV_FREE);
        // 前の余りを空きにする（nb は使用中）
        make_free(h, b);
        h->in_use += bsize(nb);
        note_use(h);
        b = nb;
    }
    size_t size = MIN_BLOCK;
    block_size_for(n, &size);   // n + align が通ったので、n も通る
    b->size |= app_flag;
    shrink(h, b, size);
    malloc_unlock();
    return payload(b);
}

void *aligned_alloc(size_t align, size_t n)
{
    return memalign(align, n);
}

int posix_memalign(void **out, size_t align, size_t n)
{
    if (align % sizeof(void *) || (align & (align - 1)))
        return EINVAL;
    void *p = memalign(align, n);
    if (!p)
        return ENOMEM;
    *out = p;
    return 0;
}

void *valloc(size_t n)
{
    return memalign(4096, n);
}

void *pvalloc(size_t n)
{
    return memalign(4096, (n + 4095) & ~(size_t)4095);
}

size_t malloc_usable_size(void *p)
{
    return p ? bsize(from_payload(p)) - HDR : 0;
}
