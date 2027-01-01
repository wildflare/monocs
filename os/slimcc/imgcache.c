// つないだ結果の覚え: 同じプログラムを 2 回目から、コンパイルのキャッシュも読まずに動かす

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../libc/heap.h"
#include "cache.h"
#include <ctype.h>
#include "run_int.h"

// ---- つないだ結果の覚え（2026-11-20。vim の起動 2.1 秒のうち、キャッシュの確かめと読み込み 1.0 秒、つなぐ 0.9 秒、
// 部品の解放 0.3 秒を、2 回目から省く） ----
// run・名前で動かすソースのプログラムを、つないだ直後のメモリのデータの写しと一緒に覚え、
// 次は写しを戻して（アプリが書き換えたデータを最初に戻す）そのまま動かす。使わないのは:
//   - 覚えたハッシュのファイル（ソース・ヘッダー）が書き換えられた（cache_src_gen が進んだ。os/slimcc/cache.c）
//   - プログラムのフォルダ（ファイルならそのフォルダ）か /usr/lib の中で何かが変わった（.c が増えた、Makefile・
//     .monocs-make・compile_flags.txt が変わった、など。image_cache_changed）
//   - オプションが違う（鍵に入れる）、入れ子のアプリ（system()）から（つないだものがアプリ用のヒープに入る）、
//     同じものが入れ子で動いている
// 覚えるのは写しと合わせて IMG_CACHE_MAX まで（カーネル用のヒープ。使っていない古いものから捨てる）。数の上限
// IMG_CACHE_N は表の大きさだけのため（2026-11-21 に 3 → 32。ユーザーと合意。3 では ls・cat などの小さなコマンド
// （数十 KB）でも埋まり、そのたびに vim が押し出された。メモリは量の上限で抑えている）
#define IMG_CACHE_N     32
#define IMG_CACHE_MAX   (64u << 20)
typedef struct {
    char key[1024];         // パスとオプション
    char root[512];         // フォルダ（絶対パス・小文字）
    unsigned gen;           // つなぐ前の cache_src_gen
    bool stale, busy;
    SlimccImage *img;
    void *pristine;         // つないだ直後のデータの写し（機械語と定数は書けないので、戻さなくてよい）
    size_t size;            // 写しの大きさ
    size_t total;           // 覚えておくのに使う量
    uint64_t used;
} ImgEntry;

static ImgEntry img_cache[IMG_CACHE_N];
static uint64_t img_clock;
static atomic_flag img_lock = ATOMIC_FLAG_INIT;

static void img_drop(ImgEntry *e)
{
    slimcc_free_image(e->img);
    free(e->pristine);
    *e = (ImgEntry){0};
}

void image_cache_changed(const char *key)
{
    watch_note(key);    // run -w（上）
    spin_lock(&img_lock);
    for (int i = 0; i < IMG_CACHE_N; i++) {
        ImgEntry *e = &img_cache[i];
        if (!e->img)
            continue;
        size_t rl = strlen(e->root);
        if (!key || !strncmp(key, e->root, rl) || !strncmp(key, "/usr/lib/", 9))
            e->stale = true;
    }
    spin_unlock(&img_lock);
}

// key のつないだ結果があり使えるなら、写しを戻して返す（使っている印を付ける）
SlimccImage *img_take(const char *key)
{
    SlimccImage *img = nullptr;
    spin_lock(&img_lock);
    for (int i = 0; i < IMG_CACHE_N; i++) {
        ImgEntry *e = &img_cache[i];
        if (!e->img || strcmp(e->key, key))
            continue;
        if (e->stale || e->gen != cache_src_gen()) {
            if (!e->busy)
                img_drop(e);
            break;
        }
        if (e->busy)
            break;
        void *mem;
        size_t size;
        slimcc_image_range(e->img, SLIMCC_DATA, &mem, &size);
        memcpy(mem, e->pristine, size);
        e->busy = true;
        e->used = ++img_clock;
        img = e->img;
        break;
    }
    spin_unlock(&img_lock);
    return img;
}

// つないだ結果を覚える（gen はつなぐ前の cache_src_gen）。覚えたら true（img はこれから覚えの持ち物）
bool img_put(const char *key, const char *root, unsigned gen, SlimccImage *img)
{
    void *mem, *p;
    size_t size, csize, ksize;
    slimcc_image_range(img, SLIMCC_CODE, &p, &csize);
    slimcc_image_range(img, SLIMCC_CONST, &p, &ksize);
    slimcc_image_range(img, SLIMCC_DATA, &mem, &size);
    size_t need = csize + ksize + size * 2;
    if (need > IMG_CACHE_MAX || strlen(key) >= sizeof img_cache[0].key)
        return false;
    malloc_kernel_begin();
    malloc_low_begin();
    char *copy = malloc(size);
    malloc_low_end();
    malloc_kernel_end();
    if (!copy)
        return false;
    memcpy(copy, mem, size);
    spin_lock(&img_lock);
    // 場所: 空き、なければ使っていない古いもの。合計が上限を超えるなら、使っていない古いものから捨てる
    for (;;) {
        size_t total = need;
        int victim = -1;
        for (int i = 0; i < IMG_CACHE_N; i++) {
            ImgEntry *e = &img_cache[i];
            if (!e->img)
                continue;
            total += e->total;
            if (!e->busy && (victim < 0 || e->used < img_cache[victim].used))
                victim = i;
        }
        bool full = true;
        for (int i = 0; i < IMG_CACHE_N; i++)
            if (!img_cache[i].img)
                full = false;
        if (total <= IMG_CACHE_MAX && !full)
            break;
        if (victim < 0) {
            spin_unlock(&img_lock);
            free(copy);
            return false;
        }
        img_drop(&img_cache[victim]);
    }
    ImgEntry *e = nullptr;
    for (int i = 0; i < IMG_CACHE_N && !e; i++)
        if (!img_cache[i].img)
            e = &img_cache[i];
    *e = (ImgEntry){.gen = gen, .busy = true, .img = img, .pristine = copy, .size = size, .total = need, .used = ++img_clock};
    snprintf(e->key, sizeof e->key, "%s", key);
    snprintf(e->root, sizeof e->root, "%s", root);
    spin_unlock(&img_lock);
    return true;
}

// run_image の終わり: 覚えたものなら残し（使っている印を外す）、そうでなければ捨てる
void img_release(SlimccImage *img)
{
    spin_lock(&img_lock);
    for (int i = 0; i < IMG_CACHE_N; i++)
        if (img_cache[i].img == img) {
            img_cache[i].busy = false;
            spin_unlock(&img_lock);
            return;
        }
    spin_unlock(&img_lock);
    slimcc_free_image(img);
}

size_t image_cache_size(void)
{
    size_t total = 0;
    spin_lock(&img_lock);
    for (int i = 0; i < IMG_CACHE_N; i++)
        if (img_cache[i].img && !img_cache[i].busy)
            total += img_cache[i].total;
    spin_unlock(&img_lock);
    return total;
}

void image_cache_drop(void)
{
    spin_lock(&img_lock);
    for (int i = 0; i < IMG_CACHE_N; i++)
        if (img_cache[i].img && !img_cache[i].busy)
            img_drop(&img_cache[i]);
    spin_unlock(&img_lock);
}

// 鍵（パスとオプション）とフォルダ（絶対パス・小文字）。作れなければ false
bool img_key(const char *path, const char *const *flags, char *key, size_t ksz, char *root, size_t rsz)
{
    char abs[512];
    for (int i = 0; flags && flags[i]; i++)
        if (slimcc_parse_opt_info(flags[i]))
            return false;       // -fopt-info（build.c の run_compile_program）
    if (!path || !realpath(path, abs))
        return false;
    struct stat st;
    if (stat(abs, &st) != 0)
        return false;
    size_t n = (size_t)snprintf(key, ksz, "%s", abs);
    for (int i = 0; flags && flags[i] && n < ksz; i++)
        n += (size_t)snprintf(key + n, ksz - n, "\x1f%s", flags[i]);
    if (n >= ksz)
        return false;
    snprintf(root, rsz, "%s", abs);
    if (!S_ISDIR(st.st_mode)) {
        char *slash = strrchr(root, '/');
        if (slash && slash != root)
            *slash = '\0';
    }
    for (char *p = root; *p; p++)
        *p = (char)tolower((unsigned char)*p);
    return true;
}
