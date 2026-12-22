// リンカ: エラー、確保、小さな表

#include "ld_int.h"

//
// エラー
//
TLS jmp_buf ld_error_jb;
TLS bool ld_verbose;

_Noreturn void ld_error(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "slimld: ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
  longjmp(ld_error_jb, 1);
}

// 確保したものはすべてここに記録し、最後にまとめて解放する
TLS static void **ld_allocs;
TLS static int ld_nalloc, ld_capalloc;

void *ld_track(void *p) {
  if (!p)
    ld_error("out of memory");
  if (ld_nalloc == ld_capalloc)
    GROW(ld_allocs, ld_capalloc);
  ld_allocs[ld_nalloc++] = p;
  return p;
}

char *ld_format(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  char *buf = ld_calloc(1, n + 1);
  va_start(ap, fmt);
  vsnprintf(buf, n + 1, fmt, ap);
  va_end(ap);
  return buf;
}

void ld_free_all(void) {
  for (int i = 0; i < ld_nalloc; i++)
    free(ld_allocs[i]);
  free(ld_allocs);
  ld_allocs = NULL;
  ld_nalloc = ld_capalloc = 0;
}

//
// 入力
//

static uint32_t str_hash(const char *s) {
  uint32_t h = 2166136261u; // FNV-1a
  for (; *s; s++)
    h = (h ^ (uint8_t)*s) * 16777619u;
  return h;
}

void *map_get(StrMap *m, const char *key) {
  if (!m->cap)
    return NULL;
  for (uint32_t i = str_hash(key) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
    if (!m->keys[i])
      return NULL;
    if (!strcmp(m->keys[i], key))
      return m->vals[i];
  }
}

static void map_grow(StrMap *m) {
  StrMap n = {.cap = m->cap ? m->cap * 2 : 256};
  n.keys = calloc(n.cap, sizeof(char *));
  n.vals = calloc(n.cap, sizeof(void *));
  if (!n.keys || !n.vals)
    ld_error("out of memory");
  for (int i = 0; i < m->cap; i++)
    if (m->keys[i])
      map_put(&n, m->keys[i], m->vals[i]);
  free(m->keys);
  free(m->vals);
  *m = n;
}

// key は呼び出し側が保持する
void map_put(StrMap *m, const char *key, void *val) {
  if ((m->used + 1) * 2 > m->cap)
    map_grow(m);
  for (uint32_t i = str_hash(key) & (m->cap - 1);; i = (i + 1) & (m->cap - 1)) {
    if (!m->keys[i]) {
      m->keys[i] = key;
      m->vals[i] = val;
      m->used++;
      return;
    }
    if (!strcmp(m->keys[i], key)) {
      m->vals[i] = val;
      return;
    }
  }
}

TLS InObj **objs;
TLS int nobj, capobj;
TLS StrMap symtab;
TLS LdSym **all_syms;
TLS int nsyms, capsyms;
