// コンパイル用のメモリ領域（ゾーン）。libslimcc.c が使う
//
// slimcc は「プロセスが終われば OS がメモリを回収する」前提で書かれていて、
// 解放しないメモリが多い。Monocs では同じカーネルの中で何度もコンパイルするので、
// コンパイル（前処理・構文解析・コード生成）の間の確保をすべてこのゾーンから行い、
// 終わったらまとめて捨てる。
// slimcc.h が SLIMCC_LIBRARY のとき、malloc などを zone_malloc などに置き換える。
// ゾーンが止まっているとき（内蔵アセンブラ、メモリ上のリンカ）は、通常のヒープを使う。

#define SLIMCC_NO_ZONE
#define SLIMCC_RAW_HEAP
#include "slimcc.h"

#define CHUNK_SIZE (1 << 20)
#define ALIGN 16

typedef struct Chunk Chunk;
struct Chunk {
  Chunk *next;
  size_t size;
  size_t used;
  _Alignas(16) char data[];
};

typedef struct {
  size_t size;
  size_t pad;
} Header;

TLS static Chunk *chunks;
TLS static Chunk *last_hit;
TLS static bool active;
TLS static size_t total;

void zone_begin(void) {
  active = true;
}

// ゾーンを止め、確保したものをすべて捨てる
void zone_end(void) {
  active = false;
  while (chunks) {
    Chunk *next = chunks->next;
    free(chunks);
    chunks = next;
  }
  last_hit = NULL;
  total = 0;
}

// 確保したものを取り出して、ゾーンを止める（手伝うコア。gen_jobs.c）
void zone_take(ZoneChunks *z) {
  *z = (ZoneChunks){chunks, total};
  active = false;
  chunks = last_hit = NULL;
  total = 0;
}

// 取り出したものを、このコアのゾーンに入れる
void zone_give(ZoneChunks *z) {
  Chunk **p = &chunks;
  while (*p)
    p = &(*p)->next;
  *p = z->chunks;
  total += z->total;
}

size_t zone_total(void) {
  return total;
}

static bool in_zone(const void *p) {
  const char *c = p;
  if (last_hit && c >= last_hit->data && c < last_hit->data + last_hit->size)
    return true;
  for (Chunk *ch = chunks; ch; ch = ch->next) {
    if (c >= ch->data && c < ch->data + ch->size) {
      last_hit = ch;
      return true;
    }
  }
  return false;
}

// ヒープが尽きた: コンパイルの途中なら、誤りで終える（戻らない）。NULL を返すと、呼び出し元はほとんど確かめずに書き込み、
// カーネルのコードの領域や NULL に書いて止まった（2026-11-20、vim を 3 コアでコンパイルしたとき）。ゾーンの外の確保
// （中間表現から渡すかけら・内蔵アセンブラ）も同じ（2026-12-29）。ゾーンを止めてから error を呼ぶ（error が使う確保は
// 通常のヒープから。足りなければそれまで）。コンパイルの途中でなければ（読み込み・つなぐとき）戻り、NULL を返す
void slimcc_out_of_memory(void) {
  gen_par_check();
  if (!slimcc_in_compile())
    return;
  active = false;
  if (slimcc_retry_small())
    cleanup_exit(1);
  error("out of memory (%zu KB used by this compilation)", total / 1024);
}

void *zone_malloc(size_t n) {
  if (!active)
    return heap_malloc(n);
  size_t need = sizeof(Header) + ((n + ALIGN - 1) & ~(size_t)(ALIGN - 1));
  if (!chunks || chunks->used + need > chunks->size) {
    size_t sz = need > CHUNK_SIZE / 4 ? need : CHUNK_SIZE;
    Chunk *ch = malloc(sizeof(Chunk) + sz);
    if (!ch) {
      slimcc_out_of_memory();
      return NULL;
    }
    ch->size = sz;
    ch->used = 0;
    if (need > CHUNK_SIZE / 4 && chunks) {
      // 大きいものは専用のチャンクにし、今のチャンクの残りは使い続ける
      ch->next = chunks->next;
      chunks->next = ch;
    } else {
      ch->next = chunks;
      chunks = ch;
    }
    Header *h = (Header *)(ch->data + ch->used);
    ch->used += need;
    h->size = n;
    total += need;
    return h + 1;
  }
  Header *h = (Header *)(chunks->data + chunks->used);
  chunks->used += need;
  h->size = n;
  total += need;
  return h + 1;
}

// ゾーンの外（通常のヒープ）に確保する（コンパイルをまたいで持つもの: tokenize のファイルの覚え、内蔵アセンブラに渡すかけら）
void *heap_malloc(size_t n) {
  void *p = malloc(n);
  if (!p && n)
    slimcc_out_of_memory();
  return p;
}

#ifdef SLIMCC_LIBRARY
void *heap_try_malloc(size_t n) {
  return malloc(n);
}
#endif

void *heap_calloc(size_t n, size_t sz) {
  void *p = calloc(n, sz);
  if (!p && n && sz)
    slimcc_out_of_memory();
  return p;
}

void *heap_realloc(void *p, size_t n) {
  void *q = realloc(p, n);
  if (!q && n)
    slimcc_out_of_memory();
  return q;
}

char *heap_strdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = heap_malloc(n);
  return p ? memcpy(p, s, n) : NULL;
}

void heap_free(void *p) {
  free(p);
}

void *zone_calloc(size_t n, size_t sz) {
  void *p = zone_malloc(n * sz);
  if (p)
    memset(p, 0, n * sz);
  return p;
}

void zone_free(void *p) {
  if (!p || in_zone(p))
    return;
  free(p);
}

void *zone_realloc(void *p, size_t n) {
  if (!p)
    return zone_malloc(n);
  if (!in_zone(p))
    return heap_realloc(p, n);
  Header *h = (Header *)p - 1;
  if (n <= h->size)
    return p;
  void *q = zone_malloc(n);
  if (q)
    memcpy(q, p, h->size);
  return q;
}

char *zone_strdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = zone_malloc(n);
  return p ? memcpy(p, s, n) : NULL;
}

char *zone_strndup(const char *s, size_t n) {
  size_t len = strnlen(s, n);
  char *p = zone_malloc(len + 1);
  if (!p)
    return NULL;
  memcpy(p, s, len);
  p[len] = '\0';
  return p;
}
