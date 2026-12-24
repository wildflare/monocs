// コンパイルのキャッシュ（cache.c・cache_dep.c・cache_clear.c）の中だけの宣言

#pragma once
#include <limits.h>
#include "cache.h"

#define CACHE_DIR       "/var/cache/slimcc"
#define CACHE_DIR_MAX   64

// ---- cache.c ----
void cache_dir(char out[CACHE_DIR_MAX]);        // 今のコンパイラのキャッシュの場所
bool cache_entry_source(const char *file, char src[PATH_MAX]);

// ---- cache_dep.c ----
// ファイルの中身を読む（全体。呼んだ側が free）。なければ NULL
char *cache_read_all(const char *path, size_t *len);
// 中身のハッシュ（覚えていれば読まない）。ファイルがなければ false
bool dep_hash(const char *path, uint64_t *size, uint64_t *hash);
// 覚えたものを引くだけ。覚えていれば true（*ok にファイルがあるか）
bool dep_known(const char *path, uint64_t *size, uint64_t *hash, bool *ok);
// 覚える（gen は調べ始める前の dep_generation。その間にどこかのファイルが書き換えられたら覚えない）
void dep_remember(const char *path, unsigned gen, bool ok, uint64_t len, uint64_t h);
unsigned dep_generation(void);
