// 内蔵アセンブラ（asm_*.c）の中だけの宣言
//
// codegen が出力するアセンブリ（GNU as の書き方）と、インラインアセンブリでよく使う命令を、AArch64 の機械語に
// 変換する。結果はセクション・シンボル・リロケーションの表（AsmObj）で返す（asm_main.c の asm_assemble）。
//
//   asm_main.c       文字列を文に分けて組み立てる流れ、始めと終わり
//   asm_core.c       一時的なメモリ、セクション、シンボル
//   asm_operand.c    字句・式の読み方、オペランドの切り分け
//   a64/asm_operand.c  レジスタ・メモリなどのオペランドの読み方
//   a64/asm_fixup.c  分岐先・番地を埋めるか、リロケーションにする
//   a64/asm_encode.c     整数の命令の符号化
//   a64/asm_ldst.c       ロード・ストア・リテラルプール・分岐
//   a64/asm_sys.c        システムレジスタ・SYS 命令・バリア
//   a64/asm_fpsimd.c     浮動小数点・SIMD、mov
//   a64/asm_insn.c       命令の名前からの振り分け
//   a64/asm_frag.c       中間表現の記録（かけら）を文字列を経ずに読む
//   asm_directive.c  アセンブラ指示
//   asm_macro.c      .macro
//   asm_save.c       結果の保存と読み込み（Monocs のコンパイルのキャッシュ）
//   asm_elf.c        ELF の .o と、比べる試験用の出力
//
// 出典: Arm Architecture Reference Manual for A-profile、C4 章（A64 命令の符号化）、
//       ELF for the Arm 64-bit Architecture（AAELF64）5.7 節（リロケーション）
//
// GNU as と同じ結果になるように、次の規則に合わせている（同じ .s を GNU as と比べて確かめる）
// - 同じセクションの、外部に公開していないシンボルへの PC 相対の分岐（b、bl、b.cond、cbz、tbz、adr）は、
//   アセンブル時に解決する。それ以外はリロケーションとして残す
// - 外部に公開していないシンボルへのリロケーション（GOT と TLS を除く）は、「セクション＋オフセット」にする
// - ldr/str の即値が、大きさの倍数でないか負なら、ldur/stur にする
#pragma once

#define SLIMCC_NO_ZONE
#include "slimcc.h"
#include <strings.h>

#include "a64/elf_reloc.h"

enum {
  FX_ABS64,
  FX_ABS32,
  FX_ABS16,
  FX_PREL32,
  FX_PREL64,
  FX_OTHER,    // そのままリロケーションにする（:lo12: など）
  FX_DIFF32,   // .word A - B（同じセクションのラベルの差。最後に定数にする）
  FX_TARGET,   // ここから先は CPU ごと（a64/asm_a64.h）
};
typedef int FixKind;

typedef struct {
  AsmSection *sec;
  int64_t ofs;
  FixKind kind;
  int rtype;        // FX_OTHER のときのリロケーションの型
  bool adjustable;  // ローカルなシンボルをセクション＋オフセットにしてよい
  char *sym;
  int64_t addend;
  int line;
  char *sub;        // FX_DIFF32 の引くシンボル
  AsmSymbol *symp;   // sym の記号（add_fixup で引いたもの。resolve_fixups で引き直さない。2026-11-27）
} Fixup;

// 式の値: 定数、またはシンボル + 定数。sub があれば、さらに sub を引く（まだ定義していないラベルの差。
// dir_data だけが受け付け、最後に同じセクションなら定数にする。switch の表引きの表。2026-11-27）
typedef struct {
  char *sym;
  int64_t val;
  char *sub;
} Expr;

#define MAX_OPS 8

// リテラルプール（ldr Rt, =式）。GNU as と同じく、セクションごと・大きさ（4 と 8）ごとにまとめ、
// .ltorg か、アセンブルの終わりにセクションの末尾へ置く。同じ値は 1 つにまとめる
typedef struct {
  AsmSection *sec;
  int size;
  char *sym;
  int64_t val;
  char *label;
} Literal;

// 命令の名前 mn が定数の文字列 lit か（1 文字目が違えば strcmp を呼ばない。assemble_insn は名前を
// strcmp の連なりで判定するので、実機で全部の命令の 1 割以上を strcmp で使っていた。2026-11-15）
#define MN_IS(lit) (mn[0] == (lit)[0] && strcmp(mn, (lit)) == 0)


// .macro と .endm（GNU as の書式の一部: 引数は \名前 で参照、名前=既定値、\@ は展開の通し番号、
// \() は区切り。引数が 1 つのマクロは、呼び出しの残り全体をその引数にする）
typedef struct Macro Macro;

struct Macro {
  Macro *next;
  char *name;
  int nparam;
  char *params[32];
  char *defaults[32];
  char *body;
  size_t len, cap;
};

// asm_core.c
extern TLS AsmObj *asm_out;
extern TLS AsmSection *asm_cur_sect;
extern TLS const char *asm_src_name;
extern TLS int asm_src_line;
extern TLS HashMap asm_symmap;
extern TLS HashMap asm_sectmap;
extern TLS int numlabel_count[10];
extern TLS Fixup *asm_fixups;
extern TLS int32_t asm_nfix, asm_capfix;
void *tmp_alloc(size_t size);
void tmp_free_all(void);
FMTCHK(1, 2) char *tmp_format(const char *fmt, ...);
FMTCHK(1, 2) NORETURN void asm_error(const char *fmt, ...);
AsmSection *asm_get_section(const char *name);
void emit_bytes(const void *p, int64_t n);
void emit_zero(int64_t n);
void do_align(int64_t align, bool fill_nop);
AsmSymbol *asm_get_symbol(const char *name);
void asm_define_label(const char *name);

// a64/asm_fixup.c
void asm_add_fixup(FixKind kind, int rtype, bool adjustable, const char *sym, int64_t addend);
void asm_resolve_fixups(void);

// asm_operand.c
extern TLS bool expr_allow_sub;  // dir_data の間だけ、まだ定義していないラベルの差を受け付ける
char *read_symbol(const char **rest, const char *p);
Expr parse_expr_all(const char *p);
int split_operands(char *s, char **ops);
// a64/asm_ldst.c（リテラルプール。.ltorg と、アセンブルの始め・終わり）
extern TLS Literal *asm_literals;
extern TLS int asm_nlit, asm_caplit;
extern TLS int asm_literal_id;
void asm_flush_literals(AsmSection *sec);

// a64/asm_insn.c
extern TLS AsmSection *asm_prev_sect;
void assemble_insn(char *mn, char **ops, int n);

// asm_directive.c
bool asm_directive(const char *name, const char *args);

// a64/asm_frag.c
void note_line(uint16_t file, uint32_t line);
void assemble_frag(int id);

// asm_macro.c
extern TLS Macro *asm_defining_macro;
void asm_free_macros(void);
Macro *asm_find_macro(const char *name);
void asm_dir_macro(const char *args);
void asm_expand_macro(Macro *m, const char *args);

// asm_main.c
void assemble_chunk(const char *text);

static inline bool has_prefix(const char *s, const char *prefix) {
  return !strncmp(s, prefix, strlen(prefix));
}

static inline char Tolower(char c) {
  return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static inline char *tmp_strndup(const char *s, size_t n) {
  size_t len = strnlen(s, n);
  char *p = tmp_alloc(len + 1);
  memcpy(p, s, len);
  p[len] = '\0';
  return p;
}

static inline char *tmp_strdup(const char *s) {
  return tmp_strndup(s, strlen(s));
}

static inline AsmSection *asm_find_section(const char *name) {
  return hashmap_get(&asm_sectmap, name);
}

static inline void emit_le(uint64_t v, int n) {
  uint8_t b[8];
  for (int i = 0; i < n; i++)
    b[i] = v >> (8 * i);
  emit_bytes(b, n);
}

// 命令を 1 つ出す（データのセクションにも置ける）
static inline void emit32(uint32_t w) {
  emit_le(w, 4);
}

// .set で別名にしたシンボルをたどる
static inline AsmSymbol *resolve_symbol(AsmSymbol *sym) {
  for (int i = 0; sym->equ && i < 100; i++) {
    AsmSymbol *t = asm_get_symbol(sym->equ);
    sym = t;
  }
  return sym;
}

static inline char *numlabel_name(int n, int idx) {
  return tmp_format(".L.asm.num.%d.%d", n, idx);
}

static inline bool is_sym_char(char c) {
  return Isalnum(c) || c == '_' || c == '.' || c == '$';
}

static inline const char *skip_space(const char *p) {
  while (*p == ' ' || *p == '\t')
    p++;
  return p;
}

static inline int64_t expr_const(Expr e) {
  if (e.sym)
    asm_error("expected a constant, but got symbol '%s'", e.sym);
  return e.val;
}

static inline int64_t parse_imm(const char *s) {
  return expr_const(parse_expr_all(s));
}

static inline int ctz32(uint32_t v) {
  int n = 0;
  while (v && !(v & 1))
    v >>= 1, n++;
  return n;
}

static inline bool in_macro_def(void) {
  return asm_defining_macro != NULL;
}

static inline void assemble_text(const char *text) {
  asm_src_line = 1;
  assemble_chunk(text);
}
