// This is an implementation of the open-addressing hash table.

#include "slimcc.h"

// Initial hash bucket size
#define INIT_SIZE 16

#define SHOULD_REHASH(_used, _cap) ((_used) * 11 / 8 >= _cap)

S_ASSERT(INIT_SIZE > 0 && SHOULD_REHASH(INIT_SIZE - 1, INIT_SIZE))

// FNV-1 の 64 ビット版の下位 32 ビット（表の大きさは 2^32 より小さいので、上位は使わない）
static uint32_t fnv_hash(const char *s, int len) {
  uint32_t hash = HASH_INIT;
  for (int i = 0; i < len; i++)
    hash = hash_step(hash, s[i]);
  return hash;
}

static HashEntry *insert_h(HashMap *map, const char *key, int keylen, uint64_t hash);

// Make room for new entries in a given hashmap by removing
// tombstones and possibly extending the bucket size.
static bool rehash(HashMap *map) {
  // Compute the size of the new hashmap.
  int32_t nkeys = 0;
  for (int32_t i = 0; i < map->capacity; i++)
    if (map->buckets[i].key && map->buckets[i].key != TOMBSTONE)
      nkeys++;

  int64_t cap = map->capacity;
  if ((int64_t)nkeys * 2 > cap) {
    cap *= 2;
    if (cap * sizeof(HashEntry) > 0x4000000)
      internal_error();
  }

  // Create a new hashmap and copy all key-values.
  HashMap map2 = {0};
  map2.buckets = calloc(cap, sizeof(HashEntry));
  if (!map2.buckets)
    return false;
  map2.capacity = cap;

  for (int i = 0; i < map->capacity; i++) {
    HashEntry *ent = &map->buckets[i];
    if (ent->key && ent->key != TOMBSTONE)
      insert_h(&map2, ent->key, ent->keylen, ent->hash)->val = ent->val;
  }

  assert(map2.used == nkeys);
  free(map->buckets);
  *map = map2;
  return true;
}

// 最初から cap（2 のべき乗）個の枠を用意する（大きくなるとわかっている表の、作り直しを省く）
void hashmap_reserve(HashMap *map, int cap) {
  if (map->buckets)
    return;
  map->buckets = calloc(cap, sizeof(HashEntry));
  map->capacity = cap;
}

uint64_t hashmap_hash(const char *key, int keylen) {
  return fnv_hash(key, keylen);
}

static HashEntry *get_entry_h(HashMap *map, const char *key, int keylen, uint64_t hash);

static HashEntry *get_entry(HashMap *map, const char *key, int keylen) {
  if (!map->buckets)
    return NULL;
  return get_entry_h(map, key, keylen, fnv_hash(key, keylen));
}

// ent から後ろの、key の項目か空きを見つける（ハッシュの合う項目があったときだけ）
static HashEntry *find_from(HashMap *map, const char *key, int keylen, HashEntry *ent) {
  uint32_t h32 = ent->hash;
  for (HashEntry *end = map->buckets + map->capacity;;) {
    if (!ent->key || (ent->hash == h32 && ent->keylen == keylen && ent->key != TOMBSTONE && !memcmp(ent->key, key, keylen)))
      return ent;
    if (++ent == end)
      ent = map->buckets;
  }
}

// key の項目。なければ、入れる所の空き（表に空きがあること）。hash は fnv_hash の値（下位 32 ビットだけでもよい）。
// ほとんどは空きに当たって終わるので、文字列を比べるのは別の関数に（呼び出しをまたいで残す値がなく、レジスタを
// 退避しなくてよい。2026-12-23）
static HashEntry *find_entry(HashMap *map, const char *key, int keylen, uint32_t h32) {
  HashEntry *ent = &map->buckets[h32 & (uint32_t)(map->capacity - 1)], *end = map->buckets + map->capacity;
  for (;;) {
    if (!ent->key)
      return ent;
    if (ent->hash == h32)
      return find_from(map, key, keylen, ent);
    if (++ent == end)
      ent = map->buckets;
  }
}

static HashEntry *get_entry_h(HashMap *map, const char *key, int keylen, uint64_t hash) {
  if (!map->buckets)
    return NULL;
  HashEntry *ent = find_entry(map, key, keylen, (uint32_t)hash);
  return ent->key ? ent : NULL;
}

// メモリが足りなければ NULL（コンパイルの途中なら、その前に誤りで抜けるので戻らない）
HashEntry *hashmap_get_or_insert_h(HashMap *map, const char *key, int keylen, uint64_t hash) {
  if (!map->buckets) {
    map->buckets = calloc(INIT_SIZE, sizeof(HashEntry));
    if (!map->buckets)
      return NULL;
    map->capacity = INIT_SIZE;
  } else if (SHOULD_REHASH((int64_t)map->used, map->capacity)) {
    if (!rehash(map))
      return NULL;
  }

  return insert_h(map, key, keylen, hash);
}

HashEntry *hashmap_get_or_insert(HashMap *map, const char *key, int keylen) {
  return hashmap_get_or_insert_h(map, key, keylen, fnv_hash(key, keylen));
}

// 表の大きさは呼ぶ側が用意してある（hash は fnv_hash の値か、その下位 32 ビット）
static HashEntry *insert_h(HashMap *map, const char *key, int keylen, uint64_t hash) {
  HashEntry *ent = find_entry(map, key, keylen, (uint32_t)hash);
  if (!ent->key) {
    ent->key = key;
    ent->keylen = keylen;
    ent->hash = (uint32_t)hash;
    map->used++;
  }
  return ent;
}

void *hashmap_get(HashMap *map, const char *key) {
  return hashmap_get2(map, key, strlen(key));
}

void *hashmap_get2(HashMap *map, const char *key, int keylen) {
  HashEntry *ent = get_entry(map, key, keylen);
  return ent ? ent->val : NULL;
}

void *hashmap_get2h(HashMap *map, const char *key, int keylen, uint64_t hash) {
  HashEntry *ent = get_entry_h(map, key, keylen, hash);
  return ent ? ent->val : NULL;
}

// メモリが足りなければ偽（コンパイルの外で使う。asm_save.c）
bool hashmap_try_put(HashMap *map, const char *key, void *val) {
  HashEntry *ent = hashmap_get_or_insert(map, key, strlen(key));
  if (ent)
    ent->val = val;
  return ent;
}

void hashmap_put(HashMap *map, const char *key, void *val) {
  hashmap_put2(map, key, strlen(key), val);
}

void hashmap_put2(HashMap *map, const char *key, int keylen, void *val) {
  HashEntry *ent = hashmap_get_or_insert(map, key, keylen);
  ent->val = val;
}

void hashmap_delete(HashMap *map, const char *key) {
  hashmap_delete2(map, key, strlen(key));
}

void hashmap_delete2(HashMap *map, const char *key, int keylen) {
  HashEntry *ent = get_entry(map, key, keylen);
  if (ent)
    ent->key = TOMBSTONE;
}

void hashmap_test(void) {
  HashMap *map = calloc(1, sizeof(HashMap));
  Arena test_arena = {0};
  arena_on(&test_arena);

  for (int i = 0; i < 5000; i++)
    hashmap_put(map, arena_format(&test_arena, "key %d", i), (void *)(size_t)i);
  for (int i = 1000; i < 2000; i++)
    hashmap_delete(map, arena_format(&test_arena, "key %d", i));
  for (int i = 1500; i < 1600; i++)
    hashmap_put(map, arena_format(&test_arena, "key %d", i), (void *)(size_t)i);
  for (int i = 6000; i < 7000; i++)
    hashmap_put(map, arena_format(&test_arena, "key %d", i), (void *)(size_t)i);

  for (int i = 0; i < 1000; i++)
    assert((size_t)hashmap_get(map, arena_format(&test_arena, "key %d", i)) == i);
  for (int i = 1000; i < 1500; i++)
    assert(hashmap_get(map, "no such key") == NULL);
  for (int i = 1500; i < 1600; i++)
    assert((size_t)hashmap_get(map, arena_format(&test_arena, "key %d", i)) == i);
  for (int i = 1600; i < 2000; i++)
    assert(hashmap_get(map, "no such key") == NULL);
  for (int i = 2000; i < 5000; i++)
    assert((size_t)hashmap_get(map, arena_format(&test_arena, "key %d", i)) == i);
  for (int i = 5000; i < 6000; i++)
    assert(hashmap_get(map, "no such key") == NULL);
  for (int i = 6000; i < 7000; i++)
    hashmap_put(map, arena_format(&test_arena, "key %d", i), (void *)(size_t)i);

  assert(hashmap_get(map, "no such key") == NULL);

  arena_off(&test_arena);

  printf("OK\n");
}
