// ファイルのキャッシュ（読み出し専用で開いたファイルの中身）と、ないとわかっているパスの覚え

#include <stdlib.h>
#include <string.h>
#include "../libc/heap.h"
#include "../kernel/lock.h"
#include "vfs_int.h"
#include "writeback.h"

// コンパイルのキャッシュが覚えたハッシュを忘れさせる（os/slimcc/cache.c。cache.h はコンパイラのヘッダーを読むので宣言だけ）
void cache_file_changed(const char *key);
void cache_tree_changed(const char *key);     // フォルダ: その下のパスも

// SD カードを使わない部分を守るロック（2026-11-12）: ファイルのキャッシュ、ないとわかっているパスの覚え、
// ファイルの表の空き（used・fc・owner）、カレントディレクトリの写し（cwd）。キャッシュに当たる open・stat と、
// キャッシュから開いたファイルの read・lseek・fstat・close は vfs_lock を取らない（ほかのコアが vfs_lock を
// 持ったまま SD カードを読み書きしている間も待たない。perf record で、ビルドの時間の約 2 割が vfs_lock の待ちだった）。
// vfs_lock を持ったまま取ってよいが、逆（vfs_fc_lock を持ったまま vfs_lock）はしない。
// キャッシュから開いたファイルの read などはロックを取らない（fc の中身は変わらず、開いている間は解放されない。
// 同じ fd を別のコアが同時に閉じるのはアプリの誤り）
struct klock vfs_fc_lock = KLOCK_INIT;

// ファイルのキャッシュ: 読み出し専用で開いたファイル（FCACHE_MAX_FILE まで）は、最初に全体を読んで
// メモリに置き、以後は SD カードを読まずにメモリから返す（セルフホストのビルドで、同じヘッダーを何十回も読むため）。
// 鍵は絶対パス（FAT は大文字と小文字を区別しないので、小文字にそろえる）。書き込みで開いたとき・削除・名前の変更で、
// そのパスのものを捨てる（開いている間は古い内容のまま読める）。合計が FCACHE_BUDGET を超えたら、使われていない
// 古いものから捨てる。SD カードをほかの機械で書き換えたときのことは考えない（差し替えたら再起動する）
#define FCACHE_MAX_FILE     (4u << 20)
#define FCACHE_BUDGET       (64u << 20)
#define BLOCKS_LEAVE        (64u << 20)     // 空きがこれより少なければ、塊のキャッシュは増やさない
static struct fcache *fc_head, *fc_tail;

// 鍵 → キャッシュ（ハッシュ表）。リストを先頭から比べていたときは、キャッシュに入っているファイルが
// 多いほど stat・open が遅く（2,559 ファイルで、picolibc のビルドの 2 回目以降が 63 → 104 秒）
#define FC_HASH 4096                // 2 の累乗
static struct fcache *fc_table[FC_HASH];
static size_t fc_total;
uint64_t fc_hits, fc_misses;
static void neg_add_locked(const char *key);

uint32_t fc_hash(const char *key)
{
    uint32_t h = 2166136261u;
    for (; *key; key++)
        h = (h ^ (uint8_t)*key) * 16777619u;
    return h;
}

static void lru_remove(struct fcache *c)
{
    if (c->prev)
        c->prev->next = c->next;
    else
        fc_head = c->next;
    if (c->next)
        c->next->prev = c->prev;
    else
        fc_tail = c->prev;
    c->next = c->prev = nullptr;
}

static void lru_push_front(struct fcache *c)
{
    c->prev = nullptr;
    c->next = fc_head;
    if (fc_head)
        fc_head->prev = c;
    fc_head = c;
    if (!fc_tail)
        fc_tail = c;
}

static void fc_unlink(struct fcache *c)
{
    lru_remove(c);
    for (struct fcache **pp = &fc_table[c->hash & (FC_HASH - 1)]; *pp; pp = &(*pp)->hnext)
        if (*pp == c) {
            *pp = c->hnext;
            break;
        }
    c->dropped = true;
    fc_total -= c->size;
    if (c->refs == 0) {
        free(c->data);
        free(c);
    }
}

void fc_release(struct fcache *c)
{
    if (--c->refs == 0 && c->dropped) {
        free(c->data);
        free(c);
    }
}

struct fcache *fc_find(const char *key)
{
    uint32_t h = fc_hash(key);
    for (struct fcache *c = fc_table[h & (FC_HASH - 1)]; c; c = c->hnext)
        if (c->hash == h && strcmp(c->key, key) == 0) {
            lru_remove(c);      // 先頭に移す
            lru_push_front(c);
            return c;
        }
    return nullptr;
}

void fc_invalidate(const char *path)
{
    char key[FCACHE_PATH];
    // コンパイルのキャッシュが覚えている、ファイルの中身のハッシュも忘れさせる（os/slimcc/cache.c。2026-11-20）
    bool ok = vfs_make_key(path, key);
    cache_file_changed(ok ? key : nullptr);
    FC_LOCK();
    if (!ok) {
        // 鍵を作れない（長すぎる）パスはキャッシュにないが、念のため全部捨てる
        while (fc_head)
            fc_unlink(fc_head);
    } else {
        struct fcache *c = fc_find(key);
        if (c)
            fc_unlink(c);
    }
    FC_UNLOCK();
}

// フォルダの名前を変えた: その下のファイルのキャッシュを捨てる（vfs_lock の中で。2026-12-27。それまでは残り、
// 前に読んだファイルが、動かした後のフォルダでも古い中身のまま見えた）
void fc_invalidate_under(const char *path)
{
    char key[FCACHE_PATH];
    bool ok = vfs_make_key(path, key);
    size_t n = ok ? strlen(key) : 0;
    cache_tree_changed(ok ? key : nullptr);
    FC_LOCK();
    for (struct fcache *c = fc_head, *next; c; c = next) {
        next = c->next;
        if (!ok || (strncmp(c->key, key, n) == 0 && c->key[n] == '/'))
            fc_unlink(c);
    }
    FC_UNLOCK();
}

// size バイトを足せるよう、使われていない古いものから捨てる
static void fc_make_room(size_t size)
{
    while (fc_total + size > FCACHE_BUDGET) {
        struct fcache *victim = fc_tail;    // 末尾（いちばん前に使ったもの）から、開かれていないもの
        while (victim && victim->refs != 0)
            victim = victim->prev;
        if (!victim)
            return;
        fc_unlink(victim);
    }
}

// 開いた fil の中身を全部読み、キャッシュに入れる。できなければ nullptr（fil はそのまま）
// （vfs_lock の中で呼ぶ。読む間は vfs_fc_lock を持たず、入れるときに取る）
struct fcache *fc_load(const char *key, FIL *fil)
{
    FSIZE_t size = f_size(fil);
    if (size > FCACHE_MAX_FILE)
        return nullptr;
    FC_LOCK();
    fc_make_room(size);
    bool room = fc_total + size <= FCACHE_BUDGET;
    FC_UNLOCK();
    if (!room)
        return nullptr;
    // キャッシュはアプリが終わっても残すので、アプリの実行中でもカーネル用のヒープから取る
    malloc_kernel_begin();
    struct fcache *c = calloc(1, sizeof(*c));
    char *data = malloc(size ? size : 1);
    malloc_kernel_end();
    if (!c || !data) {
        free(c);
        free(data);
        return nullptr;
    }
    UINT n;
    diskio_no_cache(true);  // 全体をここで覚えるので、塊のキャッシュ（blockcache.c）には入れない
    FRESULT r = f_read(fil, data, size, &n);
    diskio_no_cache(false);
    if (r != FR_OK || n != size) {
        free(c);
        free(data);
        f_lseek(fil, 0);
        return nullptr;
    }
    strcpy(c->key, key);
    c->data = data;
    c->size = size;
    FILINFO info;
    bool have_info = f_stat(key, &info) == FR_OK;
    c->stamp = have_info ? (uint32_t)info.fdate << 16 | info.ftime : 0;
    c->hash = fc_hash(key);
    FC_LOCK();
    c->hnext = fc_table[c->hash & (FC_HASH - 1)];
    fc_table[c->hash & (FC_HASH - 1)] = c;
    lru_push_front(c);
    fc_total += size;
    c->refs++;              // 開く fd の分（呼び出し元が使う。vfs_fc_lock を外す前に数える）
    FC_UNLOCK();
    return c;
}

// ないとわかっているパス（負のキャッシュ）。コンパイラはヘッダーを -I のディレクトリの順に探すので、
// ないファイルを何度も開こうとする。FatFs はそのたびにディレクトリを端から読む（picolibc のビルドで
// SD カードから 760MB 読んでいた）。開けなかった・stat できなかったパスを覚えておき、そのパスにファイルや
// ディレクトリを作ったら（O_CREAT・mkdir・rename の行き先）、そのパスを忘れる。いっぱいになったら全部忘れる
#define NEG_SLOTS   8192                // 2 の累乗
static struct {
    uint32_t hash;                      // 0 は空き
    char key[FCACHE_PATH];
} neg[NEG_SLOTS];

static unsigned neg_count;
static uint64_t neg_hits;

static uint32_t neg_hash(const char *key)
{
    uint32_t h = 2166136261u;
    for (; *key; key++)
        h = (h ^ (uint8_t)*key) * 16777619u;
    return h ? h : 1;
}

static int neg_find(const char *key, uint32_t h)
{
    for (uint32_t i = h & (NEG_SLOTS - 1);; i = (i + 1) & (NEG_SLOTS - 1)) {
        if (!neg[i].hash)
            return -1;
        if (neg[i].hash == h && !strcmp(neg[i].key, key))
            return (int)i;
    }
}

bool neg_has(const char *key)
{
    if (!neg_count || neg_find(key, neg_hash(key)) < 0)
        return false;
    neg_hits++;
    return true;
}

void neg_add(const char *key)
{
    FC_LOCK();
    neg_add_locked(key);
    FC_UNLOCK();
}

static void neg_add_locked(const char *key)
{
    uint32_t h = neg_hash(key);
    if (neg_find(key, h) >= 0)
        return;
    if (neg_count >= NEG_SLOTS / 2) {   // 半分を超えたら全部忘れる（探す手間が増えないように）
        memset(neg, 0, sizeof(neg));
        neg_count = 0;
    }
    uint32_t i = h & (NEG_SLOTS - 1);
    while (neg[i].hash)
        i = (i + 1) & (NEG_SLOTS - 1);
    neg[i].hash = h;
    strcpy(neg[i].key, key);
    neg_count++;
}

// path にファイルか空のフォルダができる: そのパスだけを忘れる（そのフォルダの下のパスは、まだない）。前は全部忘れていて、
// コンパイルの結果を 1 つ保存するたびに、ないヘッダーを SD カードのフォルダで探し直していた（2026-12-27）。
// tree なら、中身のあるフォルダが来る（名前を変えた）: 下のパスもあることになるので、全部忘れる
void neg_forget(const char *path, bool tree)
{
    char key[FCACHE_PATH];
    FC_LOCK();
    if (!neg_count) {
        // 何も覚えていない
    } else if (tree || !vfs_make_key(path, key)) {
        memset(neg, 0, sizeof(neg));
        neg_count = 0;
    } else {
        int at = neg_find(key, neg_hash(key));
        if (at >= 0) {
            // 抜いた枠の後ろに続くもののうち、その枠を通って探すものを詰める（探すのは空きの枠まで）
            uint32_t hole = (uint32_t)at;
            for (uint32_t i = (hole + 1) & (NEG_SLOTS - 1); neg[i].hash; i = (i + 1) & (NEG_SLOTS - 1)) {
                uint32_t home = neg[i].hash & (NEG_SLOTS - 1);
                if (((i - home) & (NEG_SLOTS - 1)) >= ((i - hole) & (NEG_SLOTS - 1))) {
                    neg[hole] = neg[i];
                    hole = i;
                }
            }
            neg[hole].hash = 0;
            neg_count--;
        }
    }
    FC_UNLOCK();
}

// 塊のキャッシュ（blockcache.c）の 1 つ。空きの少ないときは増やさない。ずっと残るので、低い番地から
void *vfs_block_alloc(size_t size)
{
    if (malloc_room() < BLOCKS_LEAVE)
        return nullptr;
    malloc_kernel_begin();
    malloc_low_begin();
    void *p = malloc(size);
    malloc_low_end();
    malloc_kernel_end();
    return p;
}

void vfs_cache_drop(void)
{
    klock_acquire(&vfs_lock);
    diskio_cache_drop();
    klock_release(&vfs_lock);
    FC_LOCK();
    for (struct fcache *c = fc_head, *next; c; c = next) {
        next = c->next;
        if (c->refs == 0)
            fc_unlink(c);
    }
    FC_UNLOCK();
}

void vfs_cache_info(struct vfs_cache_info *info)
{
    FC_LOCK();
    *info = (struct vfs_cache_info){.bytes = fc_total, .hits = fc_hits, .misses = fc_misses,
                                    .missing = neg_count, .missing_hits = neg_hits};
    for (struct fcache *c = fc_head; c; c = c->next)
        info->files++;
    info->blocks = diskio_cache_size(&info->block_hits);
    FC_UNLOCK();
}
