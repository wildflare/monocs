// 字句解析: ファイルを読む、読んだものの覚え、行のつなぎ

#include "tok_int.h"

// add_display_file の表（tokenize_reset で消す）
TLS static HashMap display_file_map;

// tokenize_file が読み込んだ内容（tokenize_reset でまとめて解放する）
TLS static StringArray owned_contents;

// 読んだファイルの中身の覚え（file_cache_set(true) から false まで。どのコアからも使い、file_cache_lock で守る。
// 最後のコアが false にしたら捨てる）。
// 同じヘッダーを読む .c をまとめてコンパイルするとき（Monocs の run DIR）、ファイルを毎回読み直さない。
// 中身は読んだ後に改行をそろえ、行末の \ を取り除いたもの（トークンはここを指すので、覚えている間は書き換えない）。
// 間にファイルが書き換えられることは考えない（まとめてコンパイルする間だけ使う）
// 字句解析の結果の記録（トークン 1 つ）。前処理はトークンを書き換え・使い回すので、トークンそのものは
// 共有できない。記録から新しいトークンを作る（文字列・文字の定数は、型などを作るため読み直す）
typedef struct {
  uint32_t off;
  uint32_t len;
  int32_t line_no;
  int32_t display_line_no;
  uint16_t kind;
  uint8_t flags;
} TokRec;

#define TOKREC_BOL 1
#define TOKREC_SPACE 2
#define TOKREC_UCN 4

// 1 つのファイルの記録。名前がキーワードかは規格で変わるので、規格ごとに持つ（tokrec_std）。
// 並びにつないだ後は書き換えない（つなぐ・たどるのは file_cache_lock の中）
typedef struct TokRecs TokRecs;
struct TokRecs {
  TokRecs *next;
  int std;
  int n;
  TokRec recs[];
};

typedef struct CachedFile CachedFile;
struct CachedFile {
  CachedFile *next;
  char *path;
  char *buf;
  SlashPos *sp;
  int len;
  TokRecs *recs;  // 字句解析の結果
};

#define FILE_CACHE_BUCKETS 256

static CachedFile *file_cache[FILE_CACHE_BUCKETS];
static int file_cache_users;
static atomic_flag file_cache_lock = ATOMIC_FLAG_INIT;
TLS static bool file_cache_on;

static void canonicalize_newline(char *p);
static void remove_backslash_newline(char *start, SlashDelta *dlt);

static void cache_lock(void) {
  while (atomic_flag_test_and_set_explicit(&file_cache_lock, memory_order_acquire))
    while (*(volatile unsigned char *)&file_cache_lock)  // 待つ間は読むだけ（書き込みを試し続けると、放すのが遅れる）
      ;
}

static void cache_unlock(void) {
  atomic_flag_clear_explicit(&file_cache_lock, memory_order_release);
}

void file_cache_set(bool on) {
  if (on == file_cache_on)
    return;
  file_cache_on = on;
  cache_lock();
  file_cache_users += on ? 1 : -1;
  if (file_cache_users == 0) {
    for (int i = 0; i < FILE_CACHE_BUCKETS; i++) {
      while (file_cache[i]) {
        CachedFile *next = file_cache[i]->next;
        heap_free(file_cache[i]->path);
        heap_free(file_cache[i]->buf);
        heap_free(file_cache[i]->sp);
        for (TokRecs *r = file_cache[i]->recs, *rn; r; r = rn) {
          rn = r->next;
          heap_free(r);
        }
        heap_free(file_cache[i]);
        file_cache[i] = next;
      }
    }
  }
  cache_unlock();
}

// メモリ上のソース（slimcc_compile で文字列を渡したとき）
TLS static const char *memfile_name;
TLS static const char *memfile_text;

void set_memory_file(const char *name, const char *text) {
  memfile_name = name;
  memfile_text = text;
}

// 何度もコンパイルするとき（libslimcc.c）に、前回の状態を消す
void tokenize_reset(void) {
  free(display_file_map.buckets);
  display_file_map = (HashMap){0};
  free(display_files.data);
  display_files = (StringArray){0};
  for (int i = 0; i < owned_contents.len; i++)
    free((void *)owned_contents.data[i]);
  free(owned_contents.data);
  owned_contents = (StringArray){0};
  current_file = NULL;
  free(keyword_map.buckets);
  keyword_map = (HashMap){0};
  free(digit_sep_buf);
  digit_sep_buf = NULL;
  digit_sep_buflen = 0;
}

// コンパイルで読んだファイル（ソースとヘッダー。deps_reset から次の deps_reset まで。コアごと）。
// Monocs のコンパイルのキャッシュが、これらの中身が変わっていないことを確かめる（slimcc_deps）
TLS static char **dep_paths;
TLS static int ndeps, capdeps;
TLS static bool deps_volatile;  // 結果が読んだファイルだけでは決まらない（__DATE__ など。deps_mark_volatile）

void deps_reset(void) {
  for (int i = 0; i < ndeps; i++)
    heap_free(dep_paths[i]);
  ndeps = 0;
  deps_volatile = false;
}

// 覚えそのものも返す（slimcc_release）
void deps_release(void) {
  deps_reset();
  heap_free(dep_paths);
  dep_paths = NULL;
  capdeps = 0;
}

void deps_mark_volatile(void) {
  deps_volatile = true;
}

bool deps_is_volatile(void) {
  return deps_volatile;
}

void deps_add(const char *path) {
  for (int i = 0; i < ndeps; i++)
    if (!strcmp(dep_paths[i], path))
      return;
  if (ndeps == capdeps) {
    int cap = capdeps ? capdeps * 2 : 64;
    char **p = heap_malloc(sizeof(char *) * cap);
    if (dep_paths)
      memcpy(p, dep_paths, sizeof(char *) * ndeps);
    heap_free(dep_paths);
    dep_paths = p;
    capdeps = cap;
  }
  size_t n = strlen(path) + 1;
  dep_paths[ndeps] = heap_malloc(n);
  memcpy(dep_paths[ndeps++], path, n);
}

const char *const *deps_get(int *n) {
  *n = ndeps;
  return (const char *const *)dep_paths;
}

static CachedFile *find_cached(const char *path) {
  cache_lock();
  CachedFile *c = file_cache[fnv32(path) % FILE_CACHE_BUCKETS];
  for (; c; c = c->next)
    if (!strcmp(c->path, path))
      break;
  cache_unlock();
  return c;
}

static bool is_literal_kind(TokenKind k) {
  return k == TK_STR || k == TK_CHAR_LIT || k == TK_CHAR_LIT_PPEV;
}

// 字句解析の結果が変わりうる設定（規格と、GNU のキーワードを使うか）
static int tokrec_std(void) {
  return opt_std * 2 + opt_gnu_keywords;
}

static TokRecs *find_recs(CachedFile *c) {
  int std = tokrec_std();
  cache_lock();
  TokRecs *r = c->recs;
  while (r && r->std != std)
    r = r->next;
  cache_unlock();
  return r;
}

// 字句解析した結果を記録する（ほかのコアも同時に記録すれば 2 つ並ぶが、中身は同じ）
static void record_tokens(CachedFile *c, Token *tok) {
  int n = 0;
  for (Token *t = tok; t; t = t->next)
    n++;
  TokRecs *rs = heap_malloc(sizeof(TokRecs) + sizeof(TokRec) * n);
  rs->std = tokrec_std();
  rs->n = n;
  int i = 0;
  for (Token *t = tok; t; t = t->next, i++)
    rs->recs[i] = (TokRec){(uint32_t)(t->loc - c->buf), (uint32_t)t->len, t->line_no, t->display_line_no,
                           (uint16_t)t->kind,
                           (uint8_t)((t->at_bol ? TOKREC_BOL : 0) | (t->has_space ? TOKREC_SPACE : 0) |
                                     (t->has_ucn ? TOKREC_UCN : 0))};
  cache_lock();
  rs->next = c->recs;
  c->recs = rs;
  cache_unlock();
}

// 記録からトークンを作る（tokenize と同じものになる）
static Token *rebuild_tokens(CachedFile *c, const TokRecs *rs, File *file, Token **end) {
  current_file = file;
  Token head = {0};
  Token *cur = &head, *prev = NULL;
  for (int i = 0; i < rs->n; i++) {
    const TokRec *r = &rs->recs[i];
    const char *loc = c->buf + r->off;
    at_bol = r->flags & TOKREC_BOL;
    has_space = r->flags & TOKREC_SPACE;
    Token *tok;
    if (is_literal_kind(r->kind)) {
      tok = read_literal(loc);
    } else {
      tok = new_token(r->kind, loc, loc + r->len);
      tok->has_ucn = r->flags & TOKREC_UCN;
    }
    tok->line_no = r->line_no;
    tok->display_line_no = r->display_line_no;
    prev = cur;
    cur = cur->next = tok;
  }
  if (end && prev && prev != &head)
    *end = prev;
  return head.next;
}

static Token *tokenize_cached(const char *path, Token **end) {
  CachedFile *c = find_cached(path);
  TokRecs *rs = c ? find_recs(c) : NULL;
  if (rs)
    return rebuild_tokens(c, rs, new_file(path, c->buf), end);
  if (c) {
    SlashDelta dlt = {0};
    if (c->len) {
      dlt.sp = malloc(sizeof(SlashPos) * c->len);
      memcpy(dlt.sp, c->sp, sizeof(SlashPos) * c->len);
      dlt.len = dlt.capacity = c->len;
    }
    Token *tok = tokenize(new_file(path, c->buf), &dlt, end);
    record_tokens(c, tok);
    return tok;
  }
  return NULL;
}

// 本文の .c を読んでいる（tokenize_main_file）。ファイルの覚えは同じヘッダーを何度も読まないためのもので、本文は
// 1 回しか読まないので入れない（vim の 134 ファイルを 3 コアでコンパイルしたとき、本文の中身と字句の記録が
// 約 80MB 残り、ヒープが尽きた。2026-11-20）
TLS static bool reading_main;

Token *tokenize_main_file(const char *path) {
  reading_main = true;
  Token *t = tokenize_file(path, NULL, NULL);
  reading_main = false;
  return t;
}

Token *tokenize_file(const char *path, Token *tok, Token **end) {
  FILE *fp;
  bool main_file = reading_main;
  reading_main = false;   // 本文が #include で読むヘッダーは覚える
  bool real_file = strcmp(path, "-") && !(memfile_name && !strcmp(path, memfile_name));
  if (real_file)
    deps_add(path);
  bool cacheable = file_cache_on && !opt_cc1_asm_pp && real_file;
  if (cacheable) {
    Token *t = tokenize_cached(path, end);
    if (t)
      return t;
  }

  if (memfile_name && !strcmp(path, memfile_name)) {
    fp = fmemopen((void *)memfile_text, strlen(memfile_text), "r");
    if (!fp)
      error("%s: cannot open the source text", path);
  } else if (strcmp(path, "-") == 0) {
    // By convention, read from stdin if a given filename is "-".
    fp = stdin;
  } else {
    fp = fopen(path, "r");
    if (!fp) {
      if (tok)
        error_tok(tok, "%s: cannot open file: %s", path, strerror(errno));
      error("%s: cannot open file: %s", path, strerror(errno));
    }
  }

  char *buf;
  size_t buflen;
  long size;
  if (fp != stdin && !fseek(fp, 0, SEEK_END) && (size = ftell(fp)) >= 0 && !fseek(fp, 0, SEEK_SET)) {
    // 大きさがわかるファイルは一度に読む（通常のヒープに置く。ファイルの覚えにもそのまま入れる）
    buf = heap_malloc(size + 2);
    buflen = fread(buf, 1, size, fp);
    fclose(fp);
    if (buflen == 0 || buf[buflen - 1] != '\n')
      buf[buflen++] = '\n';
    buf[buflen] = '\0';
  } else {
    FILE *out = open_memstream(&buf, &buflen);

    // Read the entire file.
    for (;;) {
      char buf2[4096];
      int n = fread(buf2, 1, sizeof(buf2), fp);
      if (n == 0)
        break;
      fwrite(buf2, 1, n, out);
    }

    if (fp != stdin)
      fclose(fp);

    // Make sure that the last line is properly terminated with '\n'.
    fflush(out);
    if (buflen == 0 || buf[buflen - 1] != '\n')
      fputc('\n', out);
    fputc('\0', out);
    bool lost = ferror(out);
    lost |= fclose(out) != 0;
    if (lost)
      error("out of memory");
  }

  // Wipe BOM markers
  if (Startswith3(buf, (char)0xef, (char)0xbb, (char)0xbf))
    buf[0] = buf[1] = buf[2] = ' ';

  canonicalize_newline(buf);

  SlashDelta dlt = {0};
  remove_backslash_newline(buf, &dlt);

  if (cacheable && !main_file) {
    // 同じファイルをほかのコアが先に覚えていたら、そちらを使う
    CachedFile *other = find_cached(path);
    if (other) {
      heap_free(buf);
      free(dlt.sp);
      return tokenize_cached(path, end);
    }
    CachedFile *c = heap_malloc(sizeof(CachedFile));
    size_t n = strlen(path) + 1;
    c->path = heap_malloc(n);
    memcpy(c->path, path, n);
    c->buf = buf;
    c->len = dlt.len;
    c->sp = NULL;
    if (dlt.len) {
      c->sp = heap_malloc(sizeof(SlashPos) * dlt.len);
      memcpy(c->sp, dlt.sp, sizeof(SlashPos) * dlt.len);
    }
    c->recs = NULL;
    unsigned h = fnv32(path) % FILE_CACHE_BUCKETS;
    cache_lock();
    c->next = file_cache[h];
    file_cache[h] = c;
    cache_unlock();
    free(dlt.sp);
    return tokenize_cached(path, end);
  } else {
    strarray_push(&owned_contents, buf);
  }
  return tokenize(new_file(path, buf), &dlt, end);
}

int add_display_file(const char *path) {
  HashMap *map = &display_file_map;
  HashEntry *ent = hashmap_get_or_insert(map, path, strlen(path));
  int *idx = ent->val;
  if (idx)
    return *idx;

  strarray_push(&display_files, path);

  idx = ent->val = arena_malloc(&pp_arena, sizeof(*idx));
  *idx = display_files.len - 1;
  return *idx;
}

File *new_file(const char *name, const char *contents) {
  File *file = calloc(1, sizeof(File));
  file->name = name;
  file->file_no = file->display_file_no = add_display_file(name);
  file->contents = contents;
  file->incl_idx = INCL_ABS;
  return file;
}

// Replaces \r or \r\n with \n.
static void canonicalize_newline(char *p) {
  char *first = strchr(p, '\r');
  if (first) {
    char *q = p = first;

    while (*p) {
      if (*p == '\r') {
        *q++ = '\n';
        p += (p[1] == '\n') + 1;
        continue;
      }
      *q++ = *p++;
    }

    *q = '\0';
  }
}

static void delta_push(SlashDelta *dlt, int pos, int cnt) {
  if (!dlt->sp) {
    dlt->sp = malloc(8 * sizeof(SlashPos));
    dlt->capacity = 8;
  } else {
    if (dlt->sp[dlt->len - 1].pos == pos) {
      dlt->sp[dlt->len - 1].cnt = cnt;
      return;
    }
  }
  if (dlt->capacity == dlt->len)
    GrowArr(dlt->sp, &dlt->capacity);

  dlt->sp[dlt->len].pos = pos;
  dlt->sp[dlt->len].cnt = cnt;
  dlt->len++;
}

// \ と改行でつないだ行を 1 行にする。つないだ数の改行は、その行の終わりに足す（行の数を変えない）
static void remove_backslash_newline(char *start, SlashDelta *dlt) {
  char *p = start;
  do {
    p = strchr(p, '\\');
    if (!p)
      return;
  } while (*++p != '\n');

  char *q = --p;      // 書く所（p は読む所。間はまとめて写す）
  int n = 0;
  for (;;) {
    // ここで p は、改行の前の \ を指す
    p += 2;
    n++;
    delta_push(dlt, q - start, n);

    // つないだ行の終わりまで。その前にまた \ と改行があれば続ける
    char *e = strchr(p, '\n');
    if (!e)
      break;
    bool more = e > p && e[-1] == '\\';
    size_t len = e - p - more;
    memmove(q, p, len);
    q += len;
    p += len;
    if (more)
      continue;
    for (; n > 0; n--)
      *q++ = '\n';
    delta_push(dlt, q - start, 0);

    // 次の \ と改行まで
    e = p;
    do {
      e = strchr(e, '\\');
    } while (e && *++e != '\n');
    if (!e)
      break;
    e--;
    memmove(q, p, e - p);
    q += e - p;
    p = e;
  }
  memmove(q, p, strlen(p) + 1);
}
