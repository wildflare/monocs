#ifndef SLIMCC_H
#define SLIMCC_H

#define _XOPEN_SOURCE 700
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__has_builtin)
# define SLIMCC_HAS_BUILTIN(x) __has_builtin(x)
#else
# define SLIMCC_HAS_BUILTIN(x) 0
#endif

#if defined(__has_attribute)
# define SLIMCC_HAS_ATTR(x) __has_attribute(x)
#else
# define SLIMCC_HAS_ATTR(x) 0
#endif

#if defined(__has_c_attribute)
# define SLIMCC_HAS_C_ATTR(x) __has_c_attribute(x)
#else
# define SLIMCC_HAS_C_ATTR(x) 0
#endif

#if defined(__has_feature)
# define SLIMCC_HAS_FEAT(x) __has_feature(x)
#else
# define SLIMCC_HAS_FEAT(x) 0
#endif

#if SLIMCC_HAS_FEAT(address_sanitizer) || defined(__SANITIZE_ADDRESS__)
# define USE_ASAN
# include <sanitizer/asan_interface.h>
#endif

#if SLIMCC_HAS_FEAT(undefined_behavior_sanitizer) || defined(__SANITIZE_UNDEFINED__)
# define USE_UBSAN
#endif

#if SLIMCC_HAS_FEAT(type_sanitizer) || defined(__SANITIZE_TYPE__)
# define USE_TYSAN
#endif

// コンパイラの状態（書き換えるファイルスコープ・関数内の静的な変数）は、ライブラリ（SLIMCC_LIBRARY。
// Monocs のカーネルに組み込む）ではコアごとに持つ（_Thread_local）。複数のコアで同時にコンパイルできるように
#ifdef SLIMCC_LIBRARY
# define TLS _Thread_local
#else
# define TLS
#endif

// ライブラリ（SLIMCC_LIBRARY）ではゾーンでまとめて捨てるので、ASan のときも逐次の解放はしない
#if (defined(USE_ASAN) || defined(__FILC__)) && !defined(SLIMCC_LIBRARY)
# define EAGER_FREE 1
#else
# define EAGER_FREE 0
#endif

#if (defined(__GNUC__) && __GNUC__ >= 3) || SLIMCC_HAS_ATTR(format)
# define FMTCHK(x, y) __attribute__((format(printf, (x), (y))))
#else
# define FMTCHK(x, y)
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
# define NORETURN _Noreturn
#elif __GNUC__ >= 3 || SLIMCC_HAS_ATTR(noreturn)
# define NORETURN __attribute__((noreturn))
#elif SLIMCC_HAS_C_ATTR(noreturn)
# define NORETURN [[noreturn]]
#else
# define NORETURN
#endif

#if defined(__SIZEOF_LONG_LONG__) && __SIZEOF_LONG_LONG__ == 8
# if SLIMCC_HAS_BUILTIN(__builtin_popcountll)
#  define Pop64(x) __builtin_popcountll((uint64_t)(x))
# endif
# if SLIMCC_HAS_BUILTIN(__builtin_ctzll)
#  define Ctz64(x) __builtin_ctzll((uint64_t)(x))
# endif
# if SLIMCC_HAS_BUILTIN(__builtin_clzll)
#  define Clz64(x) __builtin_clzll((uint64_t)(x))
# endif
#endif

#if defined(__has_include)
# if __has_include(<stdbit.h>)
#  include <stdbit.h>
#  ifndef Pop64
#   define Pop64(x) (int)stdc_count_ones((uint64_t)(x))
#  endif
#  ifndef Ctz64
#   define Ctz64(x) (int)stdc_trailing_zeros((uint64_t)(x))
#  endif
#  ifndef Clz64
#   define Clz64(x) (int)stdc_leading_zeros((uint64_t)(x))
#  endif
# endif
#endif

#ifndef Pop64
# define Pop64(x) _pop64_impl(x)
static inline int _pop64_impl(uint64_t v) {
  int cnt = 0;
  for (; v; cnt++)
    v &= v - 1;
  return cnt;
}
#endif

#ifndef Ctz64
# define Ctz64(x) _ctz64_impl(x)
static inline int _ctz64_impl(uint64_t v) {
  return Pop64((v & -v) - 1);
}
#endif

#ifdef __clang__
# pragma clang diagnostic ignored "-Wswitch"
#endif

#if defined(__GNUC__)
# define BUFF_CAST(_t, _ptr)  \
   __extension__({            \
    union U {                 \
      char _m1;               \
      _t _m2;                 \
    };                        \
    ((union U *)(_ptr))->_m2; \
   })
#else
# define BUFF_CAST(_t, _ptr) (*((_t *)(_ptr)))
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
# define S_ASSERT(x) static_assert((x), "");
#else
# define S_ASSERT(x)
#endif

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
# define ANON_UNION_START union {
# define ANON_UNION_END \
   }                    \
   ;
#else
# define ANON_UNION_START
# define ANON_UNION_END
#endif

#define MAX(x, y) ((x) < (y) ? (y) : (x))
#define MIN(x, y) ((x) < (y) ? (x) : (y))

#define Ucast(c) (unsigned int)(unsigned char)(c)
#define Inrange(c, x, y) ((Ucast(c) - Ucast(x)) <= (Ucast(y) - Ucast(x)))
#define Isdigit(c) Inrange((c), '0', '9')
#define Isalpha(c) Inrange((c) | 0x20, 'a', 'z')
#define Isalnum(c) (Isalpha(c) || Isdigit(c))
#define Isxdigit(c) (Isdigit(c) || Inrange((c) | 0x20, 'a', 'f'))
#define Casecmp(c, a) (((c) | 0x20) == a)

#ifdef BOOTSTRAP_NO_LDOUBLE
typedef double long_double_t;
#else
typedef long double long_double_t;
#endif

typedef struct Type Type;
typedef struct Node Node;
typedef struct Member Member;
typedef struct Relocation Relocation;
typedef struct LocalLabel LocalLabel;
typedef struct EnumVal EnumVal;
typedef union FPVal FPVal;
typedef struct CxVal CxVal;
typedef struct AsmContext AsmContext;
typedef struct FuncObj FuncObj;
typedef struct SlashDelta SlashDelta;

//
// alloc.c
//

typedef struct Pool Pool;
typedef struct {
  Pool *cur;
  Pool *head;
  int used;
} Arena;

char *arena_format(Arena *arena, const char *fmt, ...);
char *arena_strdup(Arena *arena, const char *str);
char *arena_copy_string(Arena *arena, const char *src, size_t len);
void arena_on(Arena *arena);
void arena_off(Arena *arena);
size_t arena_size(Arena *arena);
Pool *pools_take(void);
void pools_give(Pool *p);
extern TLS bool ast_arena_keep;
void *arena_calloc(Arena *a, size_t sz);
void *arena_malloc(Arena *a, size_t sz);

bool check_mem_usage(void);

extern TLS Arena ast_arena;
extern TLS Arena cc1_arena;
extern TLS Arena pp_arena;
extern TLS bool free_alloc;

//
// hashmap.c
//

typedef struct {
  const char *key;
  int keylen;
  uint32_t hash;    // fnv_hash の下位 32 ビット（引くときに memcmp の前に比べる、作り直しで計算し直さない。2026-12-18）
  void *val;
} HashEntry;

typedef struct {
  HashEntry *buckets;
  int32_t capacity;
  int32_t used;
} HashMap;

HashEntry *hashmap_get_or_insert(HashMap *map, const char *key, int keylen);
void *hashmap_get(HashMap *map, const char *key);
void *hashmap_get2(HashMap *map, const char *key, int keylen);
void hashmap_put(HashMap *map, const char *key, void *val);
void hashmap_put2(HashMap *map, const char *key, int keylen, void *val);
void hashmap_delete(HashMap *map, const char *key);
void hashmap_delete2(HashMap *map, const char *key, int keylen);
void hashmap_test(void);
void hashmap_reserve(HashMap *map, int cap);
bool hashmap_try_put(HashMap *map, const char *key, void *val);
uint64_t hashmap_hash(const char *key, int keylen);
void *hashmap_get2h(HashMap *map, const char *key, int keylen, uint64_t hash);
HashEntry *hashmap_get_or_insert_h(HashMap *map, const char *key, int keylen, uint64_t hash);

// Represents a deleted hash entry
#define TOMBSTONE ((void *)-1)

//
// strings.c
//

#define GrowArr(_data, _cap)                         \
  do {                                               \
    _data = grow_array(_data, sizeof(*_data), _cap); \
  } while (0)

typedef struct {
  const char **data;
  int32_t capacity;
  int32_t len;
} StringArray;

void *grow_array(void *data, size_t sz, int32_t *cap);
uint32_t fnv32(const char *s);
void strarray_push(StringArray *arr, const char *s);
char *format(const char *fmt, ...) FMTCHK(1, 2);

// 部品ごとの宣言（この順に読む）
#include "slimcc_tok.h"
#include "slimcc_ast.h"
#include "slimcc_type.h"
#include "slimcc_asm.h"

//
// unicode.c
//

int encode_utf8(char *buf, uint32_t c);
uint32_t decode_utf8(const char **new_pos, const char *p);
bool is_ident1(uint32_t c);
bool is_ident2(uint32_t c);
int display_width(const char *p, int len);

//
// platform.c
//

void platform_init_driver(void);
void platform_init_cc1(void);
void platform_stdinc_paths(StringArray *paths);
void platform_search_dirs(StringArray *paths);
void run_assembler(StringArray *as_args, const char *input, const char *output);
void run_linker(StringArray *paths, StringArray *args, const char *output);

#include "slimcc_opts.h"

// SLIMCC_LIBRARY（libslimcc.c として何度もコンパイルする）とき、コンパイル中の確保はゾーン（zone.c）から行い、
// コンパイルの終わりにまとめて捨てる。zone.c、asm_*.c、memlink*.c、libslimcc.c は SLIMCC_NO_ZONE で除く
void zone_begin(void);
void zone_end(void);
size_t zone_total(void);
typedef struct {
  void *chunks;
  size_t total;
} ZoneChunks;
void zone_take(ZoneChunks *z);
void zone_give(ZoneChunks *z);
void slimcc_helper_begin(ZoneChunks *z);         // libslimcc.c
void slimcc_helper_end(ZoneChunks *z);
void slimcc_out_of_memory(void);
bool slimcc_retry_small(void);          // libslimcc.c
bool slimcc_in_compile(void);           // libslimcc.c
void *zone_malloc(size_t n);
void *zone_calloc(size_t n, size_t sz);
void *zone_realloc(void *p, size_t n);
void zone_free(void *p);
char *zone_strdup(const char *s);
char *zone_strndup(const char *s, size_t n);
void alloc_reset(void);
#ifdef SLIMCC_LIBRARY
void *heap_malloc(size_t n);
void *heap_try_malloc(size_t n);        // 足りなければ NULL
void *heap_calloc(size_t n, size_t sz);
void *heap_realloc(void *p, size_t n);
char *heap_strdup(const char *s);
void heap_free(void *p);
#else
# define heap_malloc(n) malloc(n)
# define heap_try_malloc(n) malloc(n)
# define heap_free(p) free(p)
#endif
void file_cache_set(bool on);
void deps_reset(void);
void deps_release(void);
void deps_add(const char *path);
void deps_mark_volatile(void);
bool deps_is_volatile(void);
const char *const *deps_get(int *n);
#if defined(SLIMCC_LIBRARY) && !defined(SLIMCC_NO_ZONE)
# define malloc(n) zone_malloc(n)
# define calloc(n, sz) zone_calloc(n, sz)
# define realloc(p, n) zone_realloc(p, n)
# define free(p) zone_free(p)
# define strdup(s) zone_strdup(s)
# define strndup(s, n) zone_strndup(s, n)
#elif defined(SLIMCC_LIBRARY) && !defined(SLIMCC_RAW_HEAP)
// ゾーンの外（通常のヒープ）だが、コンパイルの途中で足りなくなったら誤りで終える（zone.c の slimcc_out_of_memory）
# define malloc(n) heap_malloc(n)
# define calloc(n, sz) heap_calloc(n, sz)
# define realloc(p, n) heap_realloc(p, n)
# define strdup(s) heap_strdup(s)
#endif

// 小さな書式の処理（strings.c）。コンパイラの中の snprintf はこれ（picolibc の vfprintf を通さない）
int slimcc_vformat(char *buf, size_t size, const char *fmt, va_list ap, bool *ok);
int slimcc_snprintf(char *buf, size_t size, const char *fmt, ...);
#define snprintf slimcc_snprintf

// 中間表現の関数の出力の記録（cc/ir_*.c）。内蔵アセンブラ（asm_*.c）が、かけら（.slimcc_frag）として
// 文字列を経ずに読む（機械語を直接作る形。2026-11-16）
// 型付きの記録のオペランド（段階 1b）。ao_print が今までと同じ文字列にする
enum { AO_REG, AO_IMM, AO_FZERO, AO_SHIFT, AO_COND, AO_TEXT, AO_SYM, AO_MEM };
enum { AOM_OFF, AOM_IDX, AOM_IDXLSL, AOM_PRE, AOM_POST, AOM_GOTLO, AOM_OFF0, AOM_LO12, AOM_IDXSX };   // AO_MEM の形（AOM_OFF0 は 0 でも #0 を書く。AOM_LO12 は :lo12:s + imm）
enum { AS_PLAIN, AS_LO12, AS_GOT, AS_TPHI, AS_TPLO };            // AO_SYM の形（AS_TPHI・AS_TPLO は :tprel_hi12:・:tprel_lo12_nc:）
typedef struct {
  uint8_t kind;
  char c;         // AO_REG: 'x' 'w' 's' 'd'
  uint8_t r;      // AO_REG・AO_MEM の土台: 0〜30、31 は xzr・wzr、32 は sp
  uint8_t mode;   // AO_MEM・AO_SYM の形
  uint8_t idx;    // AO_MEM の添字（x のレジスタ）
  uint8_t sh;     // AO_MEM の lsl・AO_SHIFT の量
  int64_t imm;    // AO_IMM の値・AO_MEM と AO_SYM のオフセット・AO_COND の条件
  const char *s;  // AO_TEXT（ラベル）・AO_SYM の名前・AO_SHIFT の名前
} AOp;

typedef struct {
  const char *s;  // IRR_LINE の行（改行なし）
  int len;
  uint8_t kind;   // IRR_*
  uint8_t nop;    // IRR_INSN のオペランドの数
  uint16_t file;  // ソースの位置（opt_line_info のとき。display_files の番号。line 0 はなし。2026-12-03）
  uint32_t line;
  bool vol;       // volatile・アトミックの読み書き（ほかの読み書きと 1 命令にまとめない）
  const char *mn; // IRR_INSN の命令の名前
  AOp op[4];
} IrRec;
enum { IRR_LINE, IRR_HOT_BEGIN, IRR_HOT_END, IRR_INSN };

typedef struct {
  IrRec *recs;
  int n;
} SlimccFrag;

extern TLS bool opt_debug_vars;   // run -g: 最適化せず局所変数をスタックに置き、変数の表を出す（落ちたときの値。2026-12-03）
extern TLS bool opt_line_info;    // 中間表現の関数の命令に、ソースの行を付ける（Monocs のアプリ。2026-12-03）
extern TLS bool opt_direct;       // 中間表現の関数をかけらで内蔵アセンブラに渡す（同じプロセスで .o まで作るとき）
const SlimccFrag *slimcc_frag_get(int id);
int slimcc_frag_nrecs(void);
void slimcc_frag_free_all(void);
typedef struct SlimccFragTab SlimccFragTab;
SlimccFragTab *slimcc_frag_tab(void);
void slimcc_frag_share(SlimccFragTab *t);
int ao_print(char *b, const AOp *o);

#endif
