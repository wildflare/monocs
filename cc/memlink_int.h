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
// - コモンシンボルは、配置したメモリの最後に置く
// - 外部のシンボルは resolve で探す（Monocs では OS API 表、Linux では dlsym）
// - bl/b が届かない（±128MB を超える）ときは、x16 を使う 16 バイトの中継コードを置く
// - 定義していない変数は GOT 経由で参照される（slimcc_compile は PIE と同じ扱いでコンパイルする）。
//   GOT は配置したメモリの中に作るので、参照先がどれだけ離れていても届く
#pragma once

#define SLIMCC_NO_ZONE
#include "slimcc.h"
#include "libslimcc.h"

#define R_ABS64 257
#define R_ABS32 258
#define R_ABS16 259
#define R_PREL64 260
#define R_PREL32 261
#define R_LD_PREL_LO19 273
#define R_ADR_PREL_LO21 274
#define R_ADR_PREL_PG_HI21 275
#define R_ADD_ABS_LO12_NC 277
#define R_LDST8_ABS_LO12_NC 278
#define R_TSTBR14 279
#define R_CONDBR19 280
#define R_JUMP26 282
#define R_CALL26 283
#define R_LDST16_ABS_LO12_NC 284
#define R_LDST32_ABS_LO12_NC 285
#define R_LDST64_ABS_LO12_NC 286
#define R_LDST128_ABS_LO12_NC 299
#define R_ADR_GOT_PAGE 311
#define R_LD64_GOT_LO12_NC 312
#define R_TLSIE_ADR_GOTTPREL_PAGE21 541
#define R_TLSIE_LD64_GOTTPREL_LO12_NC 542
#define R_TLSLE_ADD_TPREL_HI12 549
#define R_TLSLE_ADD_TPREL_LO12_NC 551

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
  uint8_t *mem;
  size_t size;
  SlimccFree *free_mem;
  HashMap syms; // 名前 → アドレス（定義したグローバル・ローカルのシンボル）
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
  uint8_t *mem;              // = img->mem
  int64_t size;              // 数えている間は、ここまでの大きさ
  bool failed;

  int64_t **sect_ofs;        // [オブジェクト][セクション] の、mem からの位置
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

// memlink.c
FMTCHK(2, 3)
void link_error(MemLink *l, const char *fmt, ...);

// memlink_reloc.c
void link_relocs(MemLink *l);

// memlink_image.c
void link_lines(MemLink *l);
void link_debug_vars(MemLink *l);
