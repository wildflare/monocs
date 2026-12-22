// 内蔵アセンブラ（asm_*.c）の中だけの宣言
//
// codegen が出力するアセンブリ（GNU as の書き方）と、インラインアセンブリでよく使う命令を、AArch64 の機械語に
// 変換する。結果はセクション・シンボル・リロケーションの表（AsmObj）で返す（asm_main.c の asm_assemble）。
//
//   asm_main.c       文字列を文に分けて組み立てる流れ、始めと終わり
//   asm_core.c       一時的なメモリ、セクション、シンボル、フィックスアップ
//   asm_operand.c    字句・式・オペランドの読み方
//   asm_encode.c     整数の命令の符号化
//   asm_ldst.c       ロード・ストア・リテラルプール・分岐
//   asm_sys.c        システムレジスタ・SYS 命令・バリア
//   asm_fpsimd.c     浮動小数点・SIMD、mov
//   asm_insn.c       命令の名前からの振り分け
//   asm_frag.c       中間表現の記録（かけら）を文字列を経ずに読む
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

// R_AARCH64_*（AAELF64 5.7 節）
#define R_ABS64 257
#define R_ABS32 258
#define R_ABS16 259
#define R_PREL64 260
#define R_PREL32 261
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
#define R_TLSDESC_ADR_PAGE21 562
#define R_TLSDESC_LD64_LO12 563
#define R_TLSDESC_ADD_LO12 564
#define R_TLSDESC_CALL 569

typedef enum {
  FX_ABS64,
  FX_ABS32,
  FX_ABS16,
  FX_PREL32,
  FX_PREL64,
  FX_B26,      // b
  FX_CALL26,   // bl
  FX_COND19,   // b.cond、cbz、cbnz
  FX_TST14,    // tbz、tbnz
  FX_LD19,     // ldr Rt, label（PC 相対のリテラル）
  FX_ADR21,    // adr
  FX_ADRP,     // adrp sym
  FX_OTHER,    // そのままリロケーションにする（:lo12: など）
  FX_DIFF32,   // .word A - B（同じセクションのラベルの差。最後に定数にする）
} FixKind;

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

typedef enum {
  RK_NONE,
  RK_X,   // x0〜x30、xzr
  RK_W,   // w0〜w30、wzr
  RK_SP,  // sp
  RK_WSP, // wsp
  RK_B,
  RK_H,
  RK_S,
  RK_D,
  RK_Q,
  RK_V,   // v0.16b などの配置指定つき
  RK_VE,  // v0.d[1] などの要素
} RegKind;

typedef struct {
  RegKind kind;
  int num;
  char arr[8]; // RK_V: "16b"、"2d" など。RK_VE: 要素の型（"d"、"s" など）
  int index;   // RK_VE の要素番号
} Reg;

// :lo12: などのリロケーション指定
typedef struct {
  char mod[24]; // "lo12"、"got_lo12" など。なければ空
  Expr e;
} RelExpr;

// シフトと拡張（lsl #3、sxtw など）
typedef enum {
  SH_NONE = -1,
  SH_LSL = 0,
  SH_LSR,
  SH_ASR,
  SH_ROR,
  EX_UXTB = 16,
  EX_UXTH,
  EX_UXTW,
  EX_UXTX,
  EX_SXTB,
  EX_SXTH,
  EX_SXTW,
  EX_SXTX,
} ShiftKind;

typedef struct {
  ShiftKind kind;
  int amount;
  bool has_amount;
} Shift;

// メモリオペランド [base], [base, #imm], [base, #imm]!, [base, xM{, ext}], [base, :lo12:sym]
typedef enum {
  AM_OFFSET,   // [base, #imm]
  AM_PRE,      // [base, #imm]!
  AM_POST,     // [base], #imm（後のオペランドで指定）
  AM_REG,      // [base, xM, ...]
  AM_RELOC,    // [base, :lo12:sym]
} AddrMode;

typedef struct {
  AddrMode mode;
  Reg base;
  int64_t imm;
  Reg index;
  Shift shift;
  RelExpr rel;
} Mem;

typedef struct {
  uint32_t size; // 0〜3
  uint32_t v;    // SIMD/FP
  uint32_t opc;
  int scale;     // アクセスの大きさ（バイト）
} LdSt;

// 転送するレジスタと命令の種類から、size・V・opc を決める
// 命令の名前 mn が定数の文字列 lit か（1 文字目が違えば strcmp を呼ばない。assemble_insn は名前を
// strcmp の連なりで判定するので、実機で全部の命令の 1 割以上を strcmp で使っていた。2026-11-15）
#define MN_IS(lit) (mn[0] == (lit)[0] && strcmp(mn, (lit)) == 0)

// ldr/str の各形式。suffix は "b"、"sh" など（ldr なら ""）。unscaled は ldur/stur
// リテラルプール（ldr Rt, =式）。GNU as と同じく、セクションごと・大きさ（4 と 8）ごとにまとめ、
// .ltorg か、アセンブルの終わりにセクションの末尾へ置く。同じ値は 1 つにまとめる
typedef struct {
  AsmSection *sec;
  int size;
  char *sym;
  int64_t val;
  char *label;
} Literal;

// SYS 命令の別名（tlbi、ic、dc、at）
typedef struct {
  const char *insn;
  const char *name;
  uint8_t op1, crn, crm, op2;
  bool has_rt;
} SysOp;

// ロード・ストアの命令の名前。suffix は ldst_info に渡す大きさと符号、unscaled は ldur・stur の仲間
typedef struct {
  const char *name;
  const char *suffix;
  bool load;
  bool unscaled;
} LdStName;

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
void asm_add_fixup(FixKind kind, int rtype, bool adjustable, const char *sym, int64_t addend);
void asm_resolve_fixups(void);

// asm_operand.c
extern TLS bool expr_allow_sub;  // dir_data の間だけ、まだ定義していないラベルの差を受け付ける
char *read_symbol(const char **rest, const char *p);
Expr parse_expr_all(const char *p);
int split_operands(char *s, char **ops);
bool parse_reg(const char *s, Reg *r);
RelExpr parse_relexpr(const char *s);
bool parse_shift(const char *s, Shift *sh);
int parse_cond(const char *s);
bool parse_mem(const char *s, Mem *m);

// asm_encode.c
bool enc_bitmask(uint64_t imm, bool is64bit, uint32_t *out);
void enc_addsub_immv(uint32_t base, bool sub, int64_t v0, uint32_t shift12);
void enc_addsub(bool sub, bool setflags, char **ops, int n);
void enc_logical2(int opc, bool invert, Reg *rd, Reg *rn, const char *op2, const char *shop);
void enc_movwide(int opc, char **ops, int n);
void enc_mov_imm(Reg *rd, int64_t v);
void enc_shift(int kind, char **ops, int n);

// asm_ldst.c
extern TLS Literal *asm_literals;
extern TLS int asm_nlit, asm_caplit;
extern TLS int asm_literal_id;
LdSt ldst_info(const char *mn, Reg *rt, bool is_load);
void asm_flush_literals(AsmSection *sec);
void enc_ldst(const char *suffix, bool is_load, bool unscaled, char **ops, int n);
void enc_ldst_mem(LdSt *lp, bool unscaled, Reg *rtp, Mem *mp);
void enc_ldstp(bool is_load, bool sw, char **ops, int n);
void enc_ldstp_mem(bool is_load, bool sw, Reg *r1p, Reg *r2p, Mem *mp, uint32_t idx);
void enc_ldstx(const char *mn, char **ops, int n);
void enc_branch(FixKind kind, uint32_t opcode, const char *target);

// asm_sys.c
const SysOp *find_sysop(const char *insn, const char *name);
uint32_t parse_sysreg(const char *s);
int parse_barrier(const char *s);

// asm_fpsimd.c
uint32_t fp_type(Reg *r);
void enc_fcvt_int(uint32_t rmode, uint32_t opcode, bool to_int, char **ops, int n);
void enc_fmov(char **ops, int n);
void enc_fcmp(bool e, char **ops, int n);
void enc_vlogic(uint32_t base, Reg *rd, Reg *rn, Reg *rm);
void enc_movi(char **ops, int n);
void enc_mov(char **ops, int n);
bool assemble_neon(const char *mn, char **ops, int n);

// asm_insn.c
extern TLS AsmSection *asm_prev_sect;
const LdStName *find_ldst(const char *mn);
void assemble_insn(char *mn, char **ops, int n);

// asm_directive.c
bool asm_directive(const char *name, const char *args);

// asm_frag.c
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

static inline void emit32(uint32_t w) {
  if (!(asm_cur_sect->flags & ASM_SHF_EXECINSTR) && asm_cur_sect->type != ASM_SHT_NOBITS)
    ; // 命令をデータのセクションに置くことも許す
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

static inline bool is_gpr(const Reg *r) {
  return r->kind == RK_X || r->kind == RK_W;
}

static inline bool is_gpr_or_sp(const Reg *r) {
  return is_gpr(r) || r->kind == RK_SP || r->kind == RK_WSP;
}

static inline bool is64(const Reg *r) {
  return r->kind == RK_X || r->kind == RK_SP;
}

static inline Reg need_gpr(const char *s) {
  Reg r;
  if (!parse_reg(s, &r) || !is_gpr(&r))
    asm_error("expected a general register: '%s'", s);
  return r;
}

static inline Reg need_gpr_sp(const char *s) {
  Reg r;
  if (!parse_reg(s, &r) || !is_gpr_or_sp(&r))
    asm_error("expected a general register or sp: '%s'", s);
  return r;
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

static inline uint32_t sf_bit(const Reg *r) {
  return is64(r) ? 1u << 31 : 0;
}

// 即値の add・sub（cmp・cmn も）では、レジスタ番号 31 は xzr ではなく sp（Rn と、フラグを立てないときの Rd）。
// GNU as と同じく xzr・wzr を誤りにする（2026-11-21。黙って sp として組み立て、slimcc の誤った「add w10, wzr, #1」
// が sp + 1 になっていた）
static inline void check_imm_zr(const Reg *rd, const Reg *rn, bool setflags) {
  if (((rn->kind == RK_X || rn->kind == RK_W) && rn->num == 31) ||
      (rd && !setflags && (rd->kind == RK_X || rd->kind == RK_W) && rd->num == 31))
    asm_error("xzr/wzr is not allowed in add/sub with an immediate (register 31 is sp there)");
}

static inline void enc_logical(int opc, bool invert, char **ops, int n) {
  if (n < 3)
    asm_error("logical instruction needs 3 operands");
  Reg rd = opc == 3 ? need_gpr(ops[0]) : need_gpr_sp(ops[0]);
  Reg rn = need_gpr(ops[1]);
  enc_logical2(opc, invert, &rd, &rn, ops[2], n >= 4 ? ops[3] : NULL);
}

// ビットフィールド（SBFM/BFM/UBFM）。opc: 0 = sbfm、1 = bfm、2 = ubfm
static inline void emit_bitfield(int opc, Reg *rd, Reg *rn, int immr, int imms) {
  uint32_t n = is64(rd) ? 1 : 0;
  emit32(sf_bit(rd) | (opc << 29) | 0x13000000 | (n << 22) | ((uint32_t)immr << 16) |
         ((uint32_t)imms << 10) | (rn->num << 5) | rd->num);
}

static inline int reg_width(const Reg *r) {
  return is64(r) ? 64 : 32;
}

// データ処理（2 ソース）: udiv、sdiv、lslv、lsrv、asrv、rorv
static inline void emit_dp2(uint32_t opcode, Reg *rd, Reg *rn, Reg *rm) {
  emit32(sf_bit(rd) | 0x1AC00000 | (rm->num << 16) | (opcode << 10) | (rn->num << 5) | rd->num);
}

// 条件つき選択（csel など）。op: 0 or 1、op2: 0 or 1
static inline void emit_condsel(uint32_t op, uint32_t op2, Reg *rd, Reg *rn, Reg *rm, int cond) {
  emit32(sf_bit(rd) | (op << 30) | 0x1A800000 | (rm->num << 16) | ((uint32_t)cond << 12) |
         (op2 << 10) | (rn->num << 5) | rd->num);
}

static inline int need_cond(const char *s) {
  int c = parse_cond(skip_space(s));
  if (c < 0)
    asm_error("bad condition: '%s'", s);
  return c;
}

static inline Reg need_fpr(const char *s) {
  Reg r;
  if (!parse_reg(s, &r) || (r.kind != RK_S && r.kind != RK_D && r.kind != RK_H))
    asm_error("expected a floating-point register: '%s'", s);
  return r;
}

// 2 ソース（fadd など）
static inline void enc_fp2(uint32_t opcode, char **ops, int n) {
  if (n != 3)
    asm_error("needs 3 operands");
  Reg rd = need_fpr(ops[0]), rn = need_fpr(ops[1]), rm = need_fpr(ops[2]);
  emit32(0x1E200800 | (fp_type(&rd) << 22) | (rm.num << 16) | (opcode << 12) | (rn.num << 5) |
         rd.num);
}

// 1 ソース（fneg など）
static inline void enc_fp1(uint32_t opcode, char **ops, int n) {
  if (n != 2)
    asm_error("needs 2 operands");
  Reg rd = need_fpr(ops[0]), rn = need_fpr(ops[1]);
  emit32(0x1E204000 | (fp_type(&rn) << 22) | (opcode << 15) | (rn.num << 5) | rd.num);
}

static inline void enc_fcvt(char **ops, int n) {
  if (n != 2)
    asm_error("fcvt needs 2 operands");
  Reg rd = need_fpr(ops[0]), rn = need_fpr(ops[1]);
  uint32_t opc = rd.kind == RK_S ? 4 : rd.kind == RK_D ? 5 : 7;
  emit32(0x1E204000 | (fp_type(&rn) << 22) | (opc << 15) | (rn.num << 5) | rd.num);
}

static inline bool in_macro_def(void) {
  return asm_defining_macro != NULL;
}

static inline void assemble_text(const char *text) {
  asm_src_line = 1;
  assemble_chunk(text);
}
