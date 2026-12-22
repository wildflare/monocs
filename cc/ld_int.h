// リンカ（ld*.c）の中だけの宣言
//
//   ld.c         slimld_link（全体の流れ）と出力
//   ld_core.c    エラー、確保、小さな表
//   ld_input.c   .o と .a を読む
//   ld_layout.c  配置と GOT
//   ld_reloc.c   リロケーション
//
// slimld: Monocs のカーネル用の静的リンカ（API は ld.h）
//
// 手順:
//   1. .o を読み、シンボルを登録する。.a は、未定義のシンボルを定義するメンバーを読み込む
//      （GNU ld と同じく、シンボル索引を先頭から見て、読み込むものがなくなるまで繰り返す。
//      .a はすべて 1 つのグループとして扱う）
//   2. セクションを配置する（os/board/rpi3/linker.ld と同じ。下の「配置」を参照）
//   3. GOT を作り、リロケーションを解決して、イメージを書き出す
//
// GNU ld と同じ結果にしている（入力セクションの並び、境界、孤立セクションの位置、
// スクリプトで定義するシンボル）。ただし GOT の項目の並びは最初に参照された順で、
// GNU ld（内部のハッシュ表の順）とは異なる。
//
// 出典: ELF の形式は System V gABI、AArch64 のリロケーションは
// 「ELF for the Arm 64-bit Architecture (AArch64)」（IHI 0056）の 5.7 節。
#pragma once

// リンカの状態は、カーネルに組み込むとき（SLIMCC_LIBRARY）コアごとに持つ（cc/slimcc.h と同じ）
#ifdef SLIMCC_LIBRARY
# define TLS _Thread_local
#else
# define TLS
#endif

#include "ld.h"
#include <errno.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX(x, y) ((x) < (y) ? (y) : (x))

// 配列を 2 倍に広げる
#define GROW(arr, cap)                                                   \
  do {                                                                   \
    (cap) = (cap) ? (cap) * 2 : 16;                                      \
    void *p_ = realloc((arr), (size_t)(cap) * sizeof(*(arr)));            \
    if (!p_)                                                             \
      ld_error("out of memory");                                         \
    (arr) = p_;                                                          \
  } while (0)
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHT_GROUP 17
#define SHF_WRITE 0x1
#define SHF_ALLOC 0x2
#define SHF_EXECINSTR 0x4
#define SHN_UNDEF 0
#define SHN_ABS 0xFFF1
#define SHN_COMMON 0xFFF2
#define STB_GLOBAL 1
#define STB_WEAK 2
#define STT_FUNC 2
#define R_AARCH64_NONE 0
#define R_AARCH64_ABS64 257
#define R_AARCH64_ABS32 258
#define R_AARCH64_ABS16 259
#define R_AARCH64_PREL64 260
#define R_AARCH64_PREL32 261
#define R_AARCH64_PREL16 262
#define R_AARCH64_LD_PREL_LO19 273
#define R_AARCH64_ADR_PREL_LO21 274
#define R_AARCH64_ADR_PREL_PG_HI21 275
#define R_AARCH64_ADD_ABS_LO12_NC 277
#define R_AARCH64_LDST8_ABS_LO12_NC 278
#define R_AARCH64_TSTBR14 279
#define R_AARCH64_CONDBR19 280
#define R_AARCH64_JUMP26 282
#define R_AARCH64_CALL26 283
#define R_AARCH64_LDST16_ABS_LO12_NC 284
#define R_AARCH64_LDST32_ABS_LO12_NC 285
#define R_AARCH64_LDST64_ABS_LO12_NC 286
#define R_AARCH64_LDST128_ABS_LO12_NC 299
#define R_AARCH64_ADR_GOT_PAGE 311
#define R_AARCH64_LD64_GOT_LO12_NC 312
#define R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21 541
#define R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC 542
#define R_AARCH64_TLSLE_ADD_TPREL_HI12 549
#define R_AARCH64_TLSLE_ADD_TPREL_LO12 550
#define R_AARCH64_TLSLE_ADD_TPREL_LO12_NC 551
#define R_AARCH64_TLSLE_LDST8_TPREL_LO12_NC 553
#define R_AARCH64_TLSLE_LDST16_TPREL_LO12_NC 555
#define R_AARCH64_TLSLE_LDST32_TPREL_LO12_NC 557
#define R_AARCH64_TLSLE_LDST64_TPREL_LO12_NC 559
#define R_AARCH64_TLSLE_LDST128_TPREL_LO12_NC 571

typedef struct OutSection OutSection;

typedef struct InObj InObj;

typedef struct {
  InObj *obj;
  int idx;
  const char *name;
  uint32_t type;
  uint64_t flags;
  uint64_t size;
  uint64_t align;
  const uint8_t *data;
  OutSection *out;
  uint64_t addr;
  bool placed;
  int rela_idx; // このセクションのリロケーション（SHT_RELA）のセクション番号。なければ 0
} InSection;

typedef struct LdSym LdSym;

struct LdSym {
  char *name;
  bool defined;
  bool weak_def;
  bool strong_ref; // 弱くない参照がある（.a のメンバーを読み込む理由になる）
  InObj *obj;      // 定義したファイル
  int shndx;
  uint64_t value;  // shndx が SHN_ABS ならアドレスそのもの
  int got;         // GOT の項目の番号（-1 は未割り当て）
};

struct InObj {
  char *name;
  uint8_t *buf;
  size_t len;
  int nsect;
  InSection *sects;
  const uint8_t *symtab;
  int nsym;
  int first_global;
  const char *strtab;
  LdSym **gsyms; // 大域シンボル（番号 first_global 以降）
  int *local_got; // 局所シンボルの GOT の項目の番号（-1 は未割り当て）
};

// 文字列をキーにする表（開番地法）
typedef struct {
  const char **keys;
  void **vals;
  int cap, used;
} StrMap;

typedef struct {
  uint32_t name;
  uint8_t info;
  uint16_t shndx;
  uint64_t value;
} ElfSym;

typedef struct {
  char *path;
  uint8_t *buf;
  size_t len;
  int nsym;
  const char **sym_names;
  uint64_t *sym_member; // メンバーのヘッダーの位置
  const char *longnames;
  size_t longnames_len;
  StrMap loaded;        // 読み込んだメンバー（位置の文字列）
} Archive;

//   . = 0x80000
//   .text   : { KEEP(*(.text.boot)) *(.text .text.*) }
//   .rodata : ALIGN(16) { *(.rodata .rodata.*) }
//   .tdata  : ALIGN(16) { __tdata_start = .; *(.tdata .tdata.*) __tdata_end = .; }
//   .tbss   : ALIGN(16) { __tbss_start = .; *(.tbss .tbss.*) __tbss_end = .; }
//   __tls_align = MAX(ALIGNOF(.tdata), ALIGNOF(.tbss));
//   .data   : ALIGN(16) { *(.data .data.*) }
//   （孤立セクション: .got、.got.plt、そのほかの書き込める PROGBITS。GNU ld と同じく .data の後）
//   .bss (NOLOAD) : ALIGN(16) { __bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(16); __bss_end = .; }
//   .stack (NOLOAD) : ALIGN(16) { . += 0x800000; __stack_top = .; }
//   .stack_smp (NOLOAD) : ALIGN(16) { __stack_smp_base = .; . += 3 * 0x800000; }
//   .tls_space (NOLOAD) : ALIGN(4096) { __tls_space = .; . += 4 * 0x100000; }
//   . = ALIGN(4096); __heap_start = .;
//   /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr) }
#define LOAD_ADDR 0x80000

struct OutSection {
  const char *name;
  uint32_t type;
  uint64_t addr;
  uint64_t size;
  uint64_t align;
  uint8_t *data; // PROGBITS の中身（配置の後で確保）
};

// GOT
typedef struct {
  LdSym *gsym;    // 大域シンボル
  InObj *obj;     // または局所シンボル（obj と番号）
  int sym;
} GotEntry;

// ld_core.c
extern TLS jmp_buf ld_error_jb;
extern TLS bool ld_verbose;
extern TLS InObj **objs;
extern TLS int nobj, capobj;
extern TLS StrMap symtab;
extern TLS LdSym **all_syms;
extern TLS int nsyms, capsyms;
_Noreturn void ld_error(const char *fmt, ...);
void *ld_track(void *p);
char *ld_format(const char *fmt, ...);
void ld_free_all(void);
void *map_get(StrMap *m, const char *key);
void map_put(StrMap *m, const char *key, void *val);

// ld_input.c
extern TLS OutSection *outs[64];
extern TLS int nout;
void add_object(char *name, uint8_t *buf, size_t len);
uint8_t *read_file(const char *path, size_t *len);
Archive *open_archive(const char *path, uint8_t *buf, size_t len);
bool scan_archive(Archive *ar);

// ld_layout.c
extern TLS GotEntry *gots;
extern TLS int ngot, capgot;
extern TLS OutSection *got_out, *gotplt_out;
extern TLS uint64_t tls_start, tls_tcb;
void layout(void);
uint64_t section_addr(InObj *o, int shndx);

// ld_reloc.c
uint64_t sym_addr(InObj *o, int symidx, bool *undef_weak);
void relocate_section(InSection *s);

static inline void *ld_calloc(size_t n, size_t size) {
  return ld_track(calloc(n ? n : 1, size ? size : 1));
}

static inline char *ld_strdup(const char *s) {
  return ld_track(strdup(s));
}

// 整列していないかもしれない場所を読み書きする（ar のメンバーは 2 バイト境界）
static inline uint64_t rd(const uint8_t *p, int n) {
  uint64_t v = 0;
  for (int i = n - 1; i >= 0; i--)
    v = (v << 8) | p[i];
  return v;
}

static inline void wr(uint8_t *p, uint64_t v, int n) {
  for (int i = 0; i < n; i++)
    p[i] = v >> (8 * i);
}

static inline uint64_t align_up(uint64_t v, uint64_t align) {
  return align > 1 ? (v + align - 1) / align * align : v;
}

static inline void map_free(StrMap *m) {
  free(m->keys);
  free(m->vals);
  *m = (StrMap){0};
}

static inline ElfSym get_sym(InObj *o, int i) {
  const uint8_t *p = o->symtab + i * 24;
  return (ElfSym){
    .name = rd(p, 4), .info = p[4], .shndx = rd(p + 6, 2), .value = rd(p + 8, 8),
  };
}

static inline int *got_slot(InObj *o, int symidx) {
  if (symidx >= o->first_global)
    return &o->gsyms[symidx]->got;
  return &o->local_got[symidx];
}

static inline uint64_t ldsym_addr(LdSym *s) {
  if (!s->defined)
    return 0; // 未定義の弱いシンボル
  if (s->shndx == SHN_ABS)
    return s->value;
  return section_addr(s->obj, s->shndx) + s->value;
}
