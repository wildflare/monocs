// メモリ上のリンカ（memlink*.c）の中だけの宣言
//
//   memlink.c        slimcc_link_many（全体の流れ）: 大きさを数え、置いて、名前の番地を決める
//   memlink_reloc.c  リロケーション
//   memlink_image.c  つないだ結果（SlimccImage）を調べる・捨てる、行の表
//
// 内蔵アセンブラの結果（AsmObj）をメモリに配置し、リロケーションを解決する
//
// 出典: ELF for the Arm 64-bit Architecture（AAELF64）5.7 節（リロケーションの計算式）、
//       Procedure Call Standard for the Arm 64-bit Architecture（AAPCS64）6.4 節（IP0 と中継コード）
//
// - 配置するのは SHF_ALLOC のセクションだけ。TLS のセクション（アプリが定義する _Thread_local の変数）は、
//   slimcc_link_tls_base で置き場所（TP からの位置）をもらったときだけ置く（2026-12-11。なければ誤り）。
//   .tdata（初期値）は配置したメモリの終わりにひな形として置き（中の再配置もそこで解決する）、.tbss はその後ろの 0。
//   Monocs がスレッドを始めるときに、TP + 位置へひな形を写す（os/kernel/apptls.c）。変数への参照は
//   local-exec（:tprel_hi12:・:tprel_lo12_nc:）と、ほかのファイルの変数への initial-exec（gottprel）を
//   movz・movk に書き換える（GNU ld と同じ）
// - 外部の TLS の変数（errno など）への initial-exec の参照は、resolve に "tls:名前" で
//   TP からのオフセットを問い合わせ、同じく movz・movk に書き換える
// - 機械語（SHF_EXECINSTR のセクションと中継コード）、定数（書けないセクション・.data.rel.ro・GOT）、データの順に、
//   4KB の境界で分けて置く。slimcc_link_areas で確保の関数をもらえば、3 つを別々の場所に置く（2026-12-26）。
//   中では 1 つの続いた位置（0〜size）で数え、番地にするのは link_at だけ
// - コモンシンボルは、データの最後に置く
// - 外部のシンボルは resolve で探す（Monocs では OS API 表、Linux では dlsym）
// - bl/b が届かない（±128MB を超える）ときは、x16 を使う 16 バイトの中継コードを置く
// - 定義していない変数は GOT 経由で参照される（slimcc_compile は PIE と同じ扱いでコンパイルする。near_externs なら直接）。
//   GOT は配置したメモリの中に作るので、参照先がどれだけ離れていても届く
#pragma once

#define SLIMCC_NO_ZONE
#include "slimcc.h"
#include "libslimcc.h"

#include "a64/elf_reloc.h"

#define STUB_SIZE 16   // 中継コード

typedef struct ImgLine {
  const uint8_t *addr;
  const char *file;
  uint32_t line;
} ImgLine;

// 番地の順に並べたシンボル（slimcc_symbol_at が初めて呼ばれたときに作る）
typedef struct SortedSym {
  const uint8_t *addr;
  const char *name;
} SortedSym;

struct SlimccImage {
  struct {
    uint8_t *mem;
    size_t size;
  } area[SLIMCC_NAREA];
  uint8_t *whole;        // 1 つの確保に並べたとき（free_area が NULL）の先頭と大きさ
  size_t whole_size;
  SlimccFree *free_mem;
  SlimccAreaFree *free_area;
  HashMap syms; // 名前 → アドレス（定義したグローバル・ローカルのシンボル）
  char *names;  // 名前の塊（まとめる前は NULL: 名前ごとに確保）
  SortedSym *sorted; // 番地の順（slimcc_symbol_at）
  int nsorted;
  // 行の表（slimcc_line_at。コンパイルのときに opt_line_info なら。番地の順、file NULL はそこから先の位置がわからない）
  ImgLine *lines;
  int nlines;
  char **lfiles;    // ファイルの名前（重ねない）
  int nlfiles;
  // run -g の変数の表（.slimcc_vars セクション。オブジェクトごとに 1 つの範囲）
  const uint8_t **dv_start;
  size_t *dv_size;
  int ndv;
  // TLS の変数（slimcc_image_tls）
  bool has_tls;
  const uint8_t *tls_init;
  size_t tls_init_size, tls_size, tls_off;
};

// つないでいる間の状態
typedef struct {
  AsmObj *const *objs;
  int nobj;
  SlimccResolver *resolve;   // 外部のシンボル
  void *ctx;
  int64_t tls_base;          // 今のアプリの TLS の置き場所（TP からの位置の下限）。負なら TLS の変数は置けない
  SlimccImage *img;
  int64_t end[SLIMCC_NAREA]; // 場所ごとの終わりの位置（機械語・定数は 4KB にそろえる）
  int64_t size;              // 数えている間は、ここまでの大きさ
  bool failed;

  int64_t **sect_ofs;        // [オブジェクト][セクション] の位置
  int64_t **tls_pos;         // TLS のセクションの、TLS の先頭からの位置
  bool any_tls;
  int64_t tls_align, tls_mem, tls_init_size, tls_size, tls_off;

  HashMap gdef;              // グローバルな定義（コモン以外）: 名前 → シンボル
  HashMap common;            // コモンシンボル: 名前 → 位置 + 1
  HashMap *locals;           // [オブジェクト] ローカルなシンボル: 名前 → 番地
  HashMap *sect_addr;        // [オブジェクト] セクション: 名前 → 番地
  HashMap tls_syms;          // TLS の変数: 名前 → TP からの位置（ローカルは tls_locals[オブジェクト]）
  HashMap *tls_locals;

  int64_t stub_base, got_base;
  HashMap stubs;             // 中継コード: 宛先の番地 → 中継コード
  HashMap got;               // GOT の項目: 宛先の番地 → 項目
  int nstub, ngot, ngot_used;
} MemLink;

// 位置 → 番地
static inline uint8_t *link_at(const MemLink *l, int64_t ofs) {
  int a = 0;
  while (a < SLIMCC_DATA && ofs >= l->end[a])
    a++;
  return l->img->area[a].mem + (ofs - (a ? l->end[a - 1] : 0));
}

// memlink.c
FMTCHK(2, 3)
void link_error(MemLink *l, const char *fmt, ...);
void link_free_image_memory(SlimccImage *img);

// a64/memlink_reloc.c
void place_stubs(MemLink *l);
void link_relocs(MemLink *l);

// memlink_image.c
void *link_keep_alloc(size_t size);       // slimcc_free_image まで残るもの（slimcc_keep_alloc か malloc）
void link_lines(MemLink *l);
void link_debug_vars(MemLink *l);
