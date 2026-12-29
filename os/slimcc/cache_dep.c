// コンパイルのキャッシュ: 読んだファイルの中身のハッシュの覚え（どのコアからも使う）
// 2026-11-20 から、アプリの実行をまたいで覚え、VFS がそのパスのファイルを書き換える・消す・名前を変えるときに忘れる
// （cache_file_changed。os/fs/fcache.c の fc_invalidate から）。前は 1 回の run の間だけ覚え、vim を起動する
// たびに 134 個のソースとヘッダー（約 13MB）を読み直してハッシュしていた（起動 2.1 秒の大部分）。ファイルの書き換えは
// すべて VFS を通る（SD カードを PC で書き換えたら再起動する。ファイルのキャッシュと同じ前提）。パスの大文字・小文字は
// 区別しない（FAT と同じ）

#define _DEFAULT_SOURCE
#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cache_int.h"
#include "../libc/heap.h"
#include "../kernel/fnv.h"
#include "cpu.h"

typedef struct DepHash DepHash;
struct DepHash {
    DepHash *next;
    uint64_t size, hash;
    bool ok;
    char path[];
};

// パスのハッシュで引く表（2026-11-16。前は 1 本のリストを頭から比べ、その間ロックを持ったままだったので、
// mi（38 ファイル、それぞれ百を超えるヘッダー）の起動で 3 つのコアがここで順番待ちになり、0.7〜13 秒かかった）
#define DEP_BUCKETS 1024
#define DEP_MAX     20000   // 覚える数の上限（超えたら全部忘れる）
static DepHash *dep_hashes[DEP_BUCKETS];
static int dep_count;
static atomic_uint dep_gen;     // 書き換えを見るたびに進める（読んでいる間に書き換えられたものを覚えない）
static atomic_uint src_gen;     // 覚えていたファイルが書き換えられた・忘れたときに進める（cache_src_gen）
static atomic_int dep_lock;

static void lock(void)
{
    // 待つ間は読むだけ（書き込みを試し続けると、持っているコアの解放が遅れる）
    SpinWait w = {0};
    while (atomic_exchange_explicit(&dep_lock, 1, memory_order_acquire))
        while (atomic_load_explicit(&dep_lock, memory_order_relaxed))
            cpu_relax_wait(&w);
}

static void unlock(void)
{
    atomic_store_explicit(&dep_lock, 0, memory_order_release);
}

// ファイルの中身を読む（全体。呼んだ側が free）。なければ NULL
char *cache_read_all(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return nullptr;
    char *buf = nullptr;
    long size;
    if (!fseek(f, 0, SEEK_END) && (size = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) &&
        (buf = malloc((size_t)size + 1))) {
        if (fread(buf, 1, (size_t)size, f) != (size_t)size) {
            free(buf);
            buf = nullptr;
        } else {
            *len = (size_t)size;
        }
    }
    fclose(f);
    return buf;
}

// 大文字・小文字をそろえたパスのハッシュ（表の枠）
static unsigned dep_bucket(const char *path)
{
    uint64_t h = FNV_OFFSET;
    for (const char *p = path; *p; p++)
        h = (h ^ (uint8_t)tolower((unsigned char)*p)) * FNV_PRIME;
    return (unsigned)(h % DEP_BUCKETS);
}

// 全部忘れる（dep_lock の中で）
static void dep_clear_locked(void)
{
    atomic_fetch_add(&src_gen, 1);  // 覚えていたものを忘れる: それを使ったつないだ結果も使えない
    for (int b = 0; b < DEP_BUCKETS; b++)
        while (dep_hashes[b]) {
            DepHash *next = dep_hashes[b]->next;
            free(dep_hashes[b]);
            dep_hashes[b] = next;
        }
    dep_count = 0;
}

void dep_forget_all(void)
{
    lock();
    dep_clear_locked();
    unlock();
}

// 枠 b の中の、key と同じ（tree ならその下も）パスを忘れる（dep_lock の中で）
static void dep_drop(unsigned b, const char *key, size_t kl, bool tree)
{
    for (DepHash **pp = &dep_hashes[b]; *pp;) {
        DepHash *d = *pp;
        if (tree ? !strncasecmp(d->path, key, kl) && (d->path[kl] == '\0' || d->path[kl] == '/' || kl == 1)
                 : !strcasecmp(d->path, key)) {
            *pp = d->next;
            free(d);
            dep_count--;
            atomic_fetch_add(&src_gen, 1);
        } else {
            pp = &d->next;
        }
    }
}

// VFS がファイルを書き換える・消す・名前を変える（key は絶対パス、小文字。NULL ならすべて）: そのパスを忘れる。
// 前はいつも下のパスまで探していて、ファイルを 1 つ作る・閉じる・消すたびに、覚えた数千のパスを全部比べていた
// （200 個の小さなファイルを作って消す時間の 6 割。2026-12-29）
void cache_file_changed(const char *key)
{
    atomic_fetch_add(&dep_gen, 1);
    image_cache_changed(key);   // つないだ結果の覚え（os/slimcc/run.c）: そのプログラムのフォルダの中が変わった
    lock();
    if (key)
        dep_drop(dep_bucket(key), key, 0, false);
    else
        dep_clear_locked();
    unlock();
}

// フォルダの名前が変わった: その下のパスも忘れる（key は上と同じ）
void cache_tree_changed(const char *key)
{
    atomic_fetch_add(&dep_gen, 1);
    image_cache_changed(key);
    lock();
    if (key)
        for (unsigned b = 0; b < DEP_BUCKETS; b++)
            dep_drop(b, key, strlen(key), true);
    else
        dep_clear_locked();
    unlock();
}

unsigned dep_generation(void)
{
    return atomic_load(&dep_gen);
}

unsigned cache_src_gen(void)
{
    return atomic_load(&src_gen);
}

// 覚えたハッシュを引く。覚えていれば true（*ok にあるか）
bool dep_known(const char *path, uint64_t *size, uint64_t *hash, bool *ok)
{
    unsigned b = dep_bucket(path);
    lock();
    for (DepHash *d = dep_hashes[b]; d; d = d->next)
        if (!strcasecmp(d->path, path)) {
            unlock();
            *size = d->size;
            *hash = d->hash;
            *ok = d->ok;
            return true;
        }
    unlock();
    return false;
}

// 覚える（gen は調べ始める前の dep_gen。その間にどこかのファイルが書き換えられたら覚えない）
void dep_remember(const char *path, unsigned gen, bool ok, uint64_t len, uint64_t h)
{
    unsigned b = dep_bucket(path);
    // アプリの実行をまたいで持つので、カーネル用のヒープから（アプリ用はアプリの終わりに捨てる）
    malloc_kernel_begin();
    DepHash *d = malloc(sizeof(DepHash) + strlen(path) + 1);
    malloc_kernel_end();
    if (!d)
        return;
    strcpy(d->path, path);
    d->ok = ok;
    d->size = len;
    d->hash = h;
    lock();
    if (atomic_load(&dep_gen) != gen) {
        free(d);            // 読んでいる間に、どこかのファイルが書き換えられた（覚えない）
    } else {
        if (dep_count >= DEP_MAX)
            dep_clear_locked();
        d->next = dep_hashes[b];
        dep_hashes[b] = d;
        dep_count++;
    }
    unlock();
}

bool dep_hash(const char *path, uint64_t *size, uint64_t *hash)
{
    bool ok;
    if (dep_known(path, size, hash, &ok))
        return ok;
    unsigned gen = dep_generation();
    size_t len = 0;
    char *buf = cache_read_all(path, &len);
    ok = buf != nullptr;
    uint64_t h = buf ? fnv64(FNV_OFFSET, buf, len) : 0;
    free(buf);
    *size = len;
    *hash = h;
    dep_remember(path, gen, ok, len, h);
    return ok;
}
