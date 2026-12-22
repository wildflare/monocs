// libslimcc（カーネルの中のコンパイラと同じ形）のメモリリークの試験。Linux で動かす（run.sh の 16）
//   slimcc-leak FILE...
// ファイルごとに、コンパイル（使い回しあり・なし）・行の表・-g・保存と読み込み・リンク・.o の書き出しを 3 回暖めてから
// 8 回繰り返し、使っているヒープの量が増えたら知らせる。誤りのあるファイルも同じ（エラーで抜ける道の解放もれを見る）

#define SLIMCC_NO_ZONE
#include "../slimcc.h"
#include "../libslimcc.h"
#include <sys/mman.h>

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

void *malloc(size_t n) {
  Live *l = __libc_malloc(sizeof(Live) + n);
  if (!l)
    return NULL;
  *l = (Live){live.prev, &live, n, __builtin_return_address(0)};
  live.prev->next = l;
  live.prev = l;
  total_live += n;
  return l + 1;
}

void free(void *p) {
  if (!p)
    return;
  Live *l = (Live *)p - 1;
  l->prev->next = l->next;
  l->next->prev = l->prev;
  total_live -= l->size;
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
  free(buf);
  link_and_free(copy);
  slimcc_free_obj(copy);
  link_and_free(obj);
  slimcc_free_obj(obj);
}

int main(int argc, char **argv) {
  argv0 = argv[0];
  if (!freopen("/dev/null", "w", stderr))
    return 2;
  int bad = 0;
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
  if (!bad)
    printf("leak: %d files, no growth\n", argc - 1);
  return bad;
}
