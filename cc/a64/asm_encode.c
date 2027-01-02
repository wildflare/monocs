// 内蔵アセンブラ: 整数の命令の符号化（Arm ARM C4 章）

#include "../asm_int.h"

//
// 命令の符号化（Arm ARM C4 章）
//

// slimcc-a64 自身でコンパイルできるよう、__builtin_popcountll などは使わない
static int popcount64(uint64_t v) {
  int n = 0;
  for (; v; v &= v - 1)
    n++;
  return n;
}

// 論理演算の即値（ビットマスク即値、C4.1.4 節）。表せなければ false
bool enc_bitmask(uint64_t imm, bool is64bit, uint32_t *out) {
  if (!is64bit) {
    imm &= 0xFFFFFFFF;
    imm |= imm << 32;
  }
  if (imm == 0 || imm == ~0ULL)
    return false;

  int size = 64;
  while (size > 2) {
    int h = size / 2;
    uint64_t m = (1ULL << h) - 1;
    if ((imm & m) != ((imm >> h) & m))
      break;
    size = h;
  }
  uint64_t mask = size == 64 ? ~0ULL : (1ULL << size) - 1;
  uint64_t e = imm & mask;
  int ones = popcount64(e);
  uint64_t target = ones == 64 ? ~0ULL : (1ULL << ones) - 1;

  for (int r = 0; r < size; r++) {
    uint64_t rot = r ? ((e >> r) | (e << (size - r))) & mask : e;
    if (rot == target) {
      uint32_t immr = (size - r) % size;
      uint32_t imms = ((~(uint32_t)(size * 2 - 1)) & 0x3F) | (ones - 1);
      uint32_t n = size == 64;
      if (!is64bit && n)
        return false;
      *out = (n << 22) | (immr << 16) | (imms << 10);
      return true;
    }
  }
  return false;
}

static void enc_addsub_imm(bool sub, bool setflags, Reg *rd, Reg *rn, const char *op, Shift *sh) {
  check_imm_zr(rd, rn, setflags);
  RelExpr re = parse_relexpr(op);
  uint32_t shift12 = 0;
  if (sh && sh->kind != SH_NONE) {
    if (sh->kind != SH_LSL || (sh->amount != 0 && sh->amount != 12))
      asm_error("shift must be lsl #0 or lsl #12");
    shift12 = sh->amount == 12;
  }
  uint32_t base = sf_bit(rd) | (sub << 30) | (setflags << 29) | 0x11000000 | (rn->num << 5) | rd->num;

  if (re.mod[0] || re.e.sym) {
    int type;
    bool adj = true;
    if (!strcmp(re.mod, "lo12"))
      type = R_ADD_ABS_LO12_NC;
    else if (!strcmp(re.mod, "tprel_hi12"))
      type = R_TLSLE_ADD_TPREL_HI12, adj = false;
    else if (!strcmp(re.mod, "tprel_lo12_nc"))
      type = R_TLSLE_ADD_TPREL_LO12_NC, adj = false;
    else if (!strcmp(re.mod, "tlsdesc_lo12"))
      type = R_TLSDESC_ADD_LO12, adj = false;
    else
      asm_error("unsupported relocation for add/sub: '%s'", op);
    if (sub)
      asm_error("relocation in sub is not supported");
    if (!re.e.sym)
      asm_error("relocation needs a symbol");
    asm_add_fixup(FX_OTHER, type, adj, re.e.sym, re.e.val);
    emit32(base | (shift12 << 22));
    return;
  }

  enc_addsub_immv(base, sub, re.e.val, shift12);
}

// add・sub の即値の本体（base はレジスタと sub・setflags を入れた命令）
void enc_addsub_immv(uint32_t base, bool sub, int64_t v0, uint32_t shift12) {
  int64_t v = v0;
  if (v < 0 && !shift12) {
    // add x0, x1, #-1 は sub x0, x1, #1
    v = -v;
    sub = !sub;
    base ^= 1u << 30;
  }
  if (!shift12 && v >= 4096 && (v & 0xFFF) == 0 && (v >> 12) < 4096) {
    v >>= 12;
    shift12 = 1;
  }
  if (v < 0 || v > 4095)
    asm_error("immediate out of range for add/sub: %" PRIi64, v0);
  emit32(base | (shift12 << 22) | ((uint32_t)v << 10));
}

static uint32_t ext_option(ShiftKind k) {
  return k - EX_UXTB;
}

// ADD/SUB（即値・シフトつきレジスタ・拡張レジスタ）
void enc_addsub(bool sub, bool setflags, char **ops, int n) {
  if (n < 3)
    asm_error("add/sub needs 3 operands");
  Reg rd = need_gpr_sp(ops[0]);
  Reg rn = need_gpr_sp(ops[1]);
  Shift sh = {.kind = SH_NONE};
  if (n >= 4 && !parse_shift(ops[3], &sh))
    asm_error("bad shift: '%s'", ops[3]);

  Reg rm;
  if (!parse_reg(ops[2], &rm)) {
    enc_addsub_imm(sub, setflags, &rd, &rn, ops[2], &sh);
    return;
  }
  if (!is_gpr(&rm))
    asm_error("bad operand: '%s'", ops[2]);

  bool use_ext = (sh.kind >= EX_UXTB) || rd.kind == RK_SP || rd.kind == RK_WSP ||
                 rn.kind == RK_SP || rn.kind == RK_WSP;
  if (use_ext) {
    uint32_t option;
    int amount = 0;
    if (sh.kind == SH_NONE || sh.kind == SH_LSL) {
      option = is64(&rd) ? 3 : 2; // UXTX / UXTW
      amount = sh.kind == SH_LSL ? sh.amount : 0;
    } else if (sh.kind >= EX_UXTB) {
      option = ext_option(sh.kind);
      amount = sh.amount;
    } else {
      asm_error("bad shift with sp");
    }
    if (amount > 4)
      asm_error("extend amount out of range");
    emit32(sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x0B200000 | (rm.num << 16) |
           (option << 13) | (amount << 10) | (rn.num << 5) | rd.num);
    return;
  }
  uint32_t shift = sh.kind == SH_NONE ? 0 : sh.kind;
  if (shift > 2)
    asm_error("bad shift for add/sub");
  emit32(sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x0B000000 | (shift << 22) |
         (rm.num << 16) | ((uint32_t)sh.amount << 10) | (rn.num << 5) | rd.num);
}

// 論理演算。opc: 0 = and、1 = orr、2 = eor、3 = ands。invert: bic、orn、eon、bics
void enc_logical2(int opc, bool invert, Reg *rd, Reg *rn, const char *op2, const char *shop) {
  Reg rm;
  if (parse_reg(op2, &rm)) {
    if (!is_gpr(&rm))
      asm_error("bad operand: '%s'", op2);
    Shift sh = {.kind = SH_NONE};
    if (shop && !parse_shift(shop, &sh))
      asm_error("bad shift: '%s'", shop);
    uint32_t shift = sh.kind == SH_NONE ? 0 : sh.kind;
    if (shift > 3)
      asm_error("bad shift for a logical instruction");
    emit32(sf_bit(rd) | (opc << 29) | 0x0A000000 | (shift << 22) | (invert << 21) |
           (rm.num << 16) | ((uint32_t)sh.amount << 10) | (rn->num << 5) | rd->num);
    return;
  }
  uint64_t imm = parse_imm(op2);
  if (invert)
    imm = ~imm;
  uint32_t bits;
  if (!enc_bitmask(imm, is64(rd), &bits))
    asm_error("immediate cannot be encoded as a bitmask: '%s'", op2);
  emit32(sf_bit(rd) | (opc << 29) | 0x12000000 | bits | (rn->num << 5) | rd->num);
}

// MOVZ/MOVN/MOVK。opc: 0 = movn、2 = movz、3 = movk
void enc_movwide(int opc, char **ops, int n) {
  Reg rd = need_gpr(ops[0]);
  int64_t imm = parse_imm(ops[1]);
  int hw = 0;
  if (n >= 3) {
    Shift sh;
    if (!parse_shift(ops[2], &sh) || sh.kind != SH_LSL || sh.amount % 16)
      asm_error("bad shift for a move wide instruction");
    hw = sh.amount / 16;
  }
  if (imm < 0 || imm > 0xFFFF || hw > (is64(&rd) ? 3 : 1))
    asm_error("immediate out of range: '%s'", ops[1]);
  emit32(sf_bit(&rd) | (opc << 29) | 0x12800000 | (hw << 21) | ((uint32_t)imm << 5) | rd.num);
}

// mov Rd, #imm（GNU as と同じく、movz、movn、ビットマスク即値の orr の順に試す）
void enc_mov_imm(Reg *rd, int64_t v) {
  bool b64 = is64(rd);
  uint64_t u = b64 ? (uint64_t)v : (uint32_t)v;
  int nhw = b64 ? 4 : 2;
  for (int hw = 0; hw < nhw; hw++) {
    if ((u & ~(0xFFFFULL << (16 * hw))) == 0) {
      emit32(sf_bit(rd) | 0x52800000 | (hw << 21) | ((uint32_t)((u >> (16 * hw)) & 0xFFFF) << 5) |
             rd->num);
      return;
    }
  }
  uint64_t nu = b64 ? ~u : (uint32_t)~u;
  for (int hw = 0; hw < nhw; hw++) {
    if ((nu & ~(0xFFFFULL << (16 * hw))) == 0) {
      emit32(sf_bit(rd) | 0x12800000 | (hw << 21) |
             ((uint32_t)((nu >> (16 * hw)) & 0xFFFF) << 5) | rd->num);
      return;
    }
  }
  uint32_t bits;
  if (enc_bitmask(u, b64, &bits)) {
    emit32(sf_bit(rd) | (1u << 29) | 0x12000000 | bits | (31 << 5) | rd->num);
    return;
  }
  asm_error("immediate cannot be moved by a single instruction: %" PRIi64, v);
}

// シフト（lsl、lsr、asr、ror）。即値ならビットフィールドの別名
void enc_shift(int kind, char **ops, int n) {
  if (n != 3)
    asm_error("shift needs 3 operands");
  Reg rd = need_gpr(ops[0]);
  Reg rn = need_gpr(ops[1]);
  Reg rm;
  if (parse_reg(ops[2], &rm)) {
    static const uint32_t opc[] = {0x8, 0x9, 0xA, 0xB};
    emit_dp2(opc[kind], &rd, &rn, &rm);
    return;
  }
  int w = reg_width(&rd);
  int64_t s = parse_imm(ops[2]);
  if (s < 0 || s >= w)
    asm_error("shift amount out of range");
  switch (kind) {
  case SH_LSL: emit_bitfield(2, &rd, &rn, (w - s) % w, w - 1 - s); return;
  case SH_LSR: emit_bitfield(2, &rd, &rn, s, w - 1); return;
  case SH_ASR: emit_bitfield(0, &rd, &rn, s, w - 1); return;
  case SH_ROR:
    // EXTR Rd, Rn, Rn, #s
    emit32(sf_bit(&rd) | 0x13800000 | (is64(&rd) << 22) | (rn.num << 16) | ((uint32_t)s << 10) |
           (rn.num << 5) | rd.num);
    return;
  }
}
