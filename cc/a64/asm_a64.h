// 内蔵アセンブラの、AArch64 の命令を読む・組み立てる部分だけの宣言
#pragma once

#include "../asm_int.h"

// 命令の中の番地を埋める形（FixKind の続き）
enum {
  FX_B26 = FX_TARGET,  // b
  FX_CALL26,   // bl
  FX_COND19,   // b.cond、cbz、cbnz
  FX_TST14,    // tbz、tbnz
  FX_LD19,     // ldr Rt, label（PC 相対のリテラル）
  FX_ADR21,    // adr
  FX_ADRP,     // adrp sym
};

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

// asm_operand.c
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
LdSt ldst_info(const char *mn, Reg *rt, bool is_load);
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
const LdStName *find_ldst(const char *mn);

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
