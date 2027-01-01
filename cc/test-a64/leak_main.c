// libslimcc（カーネルの中のコンパイラと同じ形）のメモリリークの試験。Linux で動かす（run.sh の 16）
//   slimcc-leak FILE...
// ファイルごとに、コンパイル（使い回しあり・なし）・行の表・-g・保存と読み込み・リンク・.o の書き出しを 3 回暖めてから
// 8 回繰り返し、使っているヒープの量が増えたら知らせる。誤りのあるファイルも同じ（エラーで抜ける道の解放もれを見る）。
// 読み込みは、メモリが足りないとき（確保を 1 か所ずつ失敗させる）に NULL を返すかも見る

#define _GNU_SOURCE
#define SLIMCC_NO_ZONE
#define SLIMCC_RAW_HEAP
#include "../slimcc.h"
#include "../libslimcc.h"
#include "par_threads.h"
#include <sys/mman.h>
#include <time.h>

// 確保を自分で数える（glibc の mallinfo2 は、使い回しのために取ってある分が混ざって揺れる）。生きている塊を 1 本の
// 鎖に持ち、もれの元（呼び出し元の番地。addr2line で関数に直す）も出せるようにする
extern void *__libc_malloc(size_t);
extern void __libc_free(void *);

typedef struct Live Live;
struct Live {
  Live *prev, *next;
  size_t size;
  void *from;
};
static Live live = {&live, &live, 0, NULL};
static size_t total_live;
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;     // SLIMCC_THREADS=N（手分け）のとき
static long fail_at;        // 0 でなければ、これから fail_at 回目の確保を失敗させる

void *malloc(size_t n) {
  if (fail_at && --fail_at == 0)
    return NULL;
  Live *l = __libc_malloc(sizeof(Live) + n);
  if (!l)
    return NULL;
  pthread_mutex_lock(&live_lock);
  *l = (Live){live.prev, &live, n, __builtin_return_address(0)};
  live.prev->next = l;
  live.prev = l;
  total_live += n;
  pthread_mutex_unlock(&live_lock);
  return l + 1;
}

void free(void *p) {
  if (!p)
    return;
  Live *l = (Live *)p - 1;
  pthread_mutex_lock(&live_lock);
  l->prev->next = l->next;
  l->next->prev = l->prev;
  total_live -= l->size;
  pthread_mutex_unlock(&live_lock);
  __libc_free(l);
}

void *calloc(size_t n, size_t sz) {
  void *p = malloc(n * sz);
  return p ? memset(p, 0, n * sz) : NULL;
}

void *realloc(void *p, size_t n) {
  void *q = malloc(n);
  if (p && q) {
    size_t old = ((Live *)p - 1)->size;
    memcpy(q, p, old < n ? old : n);
    free(p);
  }
  if (q)
    ((Live *)q - 1)->from = __builtin_return_address(0);
  return q;
}

static size_t in_use(void) {
  return total_live;
}

// mark より後に確保して残っているもの（10 個まで）
static void show_live(Live *mark) {
  int n = 0;
  for (Live *l = mark->next; l != &live && n < 10; l = l->next, n++)
    printf("  %zu bytes from %p\n", l->size, l->from);
}

static void *resolve(const char *name, void *ctx) {
  (void)ctx;
  return strstr(name, "nosuch") ? NULL : (void *)resolve;
}

static void *alloc_exec(size_t n) {
  void *p = mmap(NULL, n, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? NULL : p;
}

static void free_exec(void *p, size_t n) {
  munmap(p, n);
}

static const char *const incs[] = {"test", "test-a64", ".", NULL};

static void link_and_free(SlimccObj *obj) {
  slimcc_link_tls_base(1024);
  SlimccImage *img = slimcc_link(obj, resolve, NULL, alloc_exec, free_exec);
  if (img) {
    int line;
    const char *file;
    slimcc_line_at(img, slimcc_symbol(img, "main"), &file, &line);
    slimcc_free_image(img);
  }
}

// 保存したものの読み込みで、いろいろな所の確保を 1 回だけ失敗させる。NULL が返り、もれないこと
static bool load_no_memory(const char *path, const char *buf, size_t len) {
  for (long at = 1;; at += at / 8 + 1) {
    size_t before = in_use();
    fail_at = at;
    SlimccObj *obj = slimcc_obj_load_mem(buf, len);
    bool failed = fail_at == 0;
    fail_at = 0;
    if (!failed) {
      slimcc_free_obj(obj);
      return true;
    }
    if (obj || in_use() != before) {
      printf("LOAD %s: allocation %ld failed, but %s\n", path, at, obj ? "it returned an object" : "memory leaked");
      slimcc_free_obj(obj);
      return false;
    }
  }
}

static bool load_failed;

static void once(const char *path, int mode) {
  SlimccOptions opt = {.include_paths = incs, .std = "gnu23", .openmp = true};
  opt.line_info = mode == 1;
  opt.debug_vars = mode == 2;
  if (mode == 3) {
    slimcc_compile_file(path, "/dev/null", &opt);
    return;
  }
  if (mode == 1)
    slimcc_cache_files(true);
  SlimccObj *obj = slimcc_compile(path, NULL, &opt);
  if (mode == 1)
    slimcc_cache_files(false);
  if (!obj)
    return;
  char *buf;
  size_t len;
  FILE *f = open_memstream(&buf, &len);
  slimcc_obj_save(obj, f);
  fclose(f);
  SlimccObj *copy = slimcc_obj_load_mem(buf, len);
  slimcc_free_obj(slimcc_obj_load_mem(buf, len / 2)); // 途中で切れたもの
  if (mode == 1 && !load_no_memory(path, buf, len))
    load_failed = true;
  free(buf);
  link_and_free(copy);
  slimcc_free_obj(copy);
  link_and_free(obj);
  slimcc_free_obj(obj);
}

int main(int argc, char **argv) {
  par_warm();
  argv0 = argv[0];
  if (!freopen("/dev/null", "w", stderr))
    return 2;
  int bad = 0;
  // glibc が初めの 1 回だけ取るもの（標準エラーの入れ物、時差）は先に
  fputs("x\n", stderr);
  localtime(&(time_t){0});
  // slimcc_release の後は、コンパイルする前から何も増えない（いちばん初めに 1 回だけ作るものは除く: 空のソースで先に作る）
  slimcc_free_obj(slimcc_compile("empty.c", "int x;", &(SlimccOptions){.include_paths = incs}));
  slimcc_release();
  Live *first = live.prev;
  size_t at_first = in_use();
  for (int i = 1; i < argc; i++)
    for (int mode = 0; mode < 4; mode++) {
      for (int k = 0; k < 3; k++)
        once(argv[i], mode);
      size_t before = in_use();
      Live *mark = live.prev; // 残っている最後のもの（そのあとに確保したものが後ろに並ぶ）
      for (int k = 0; k < 8; k++)
        once(argv[i], mode);
      long d = (long)(in_use() - before);
      if (d > 0) {
        printf("LEAK %s mode %d: %+ld bytes / 8\n", argv[i], mode, d);
        show_live(mark);
        bad = 1;
      }
    }
  slimcc_release();
  if (in_use() != at_first) {
    printf("KEPT after slimcc_release: %+ld bytes\n", (long)(in_use() - at_first));
    show_live(first);
    bad = 1;
  }
  bad |= load_failed;
  if (!bad)
    printf("leak: %d files, no growth\n", argc - 1);
  return bad;
}
