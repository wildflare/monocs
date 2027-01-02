// 内蔵アセンブラ: 命令の名前からの振り分け

#include "../asm_int.h"

static const LdStName ldst_names[] = {
  {"ldr", "", true, false},     {"str", "", false, false},     {"ldrb", "b", true, false},
  {"strb", "b", false, false},  {"ldrh", "h", true, false},    {"strh", "h", false, false},
  {"ldrsb", "sb", true, false}, {"ldrsh", "sh", true, false},  {"ldrsw", "sw", true, false},
  {"ldur", "", true, true},     {"stur", "", false, true},     {"ldurb", "b", true, true},
  {"sturb", "b", false, true},  {"ldurh", "h", true, true},    {"sturh", "h", false, true},
  {"ldursb", "sb", true, true}, {"ldursh", "sh", true, true},  {"ldursw", "sw", true, true},
};

const LdStName *find_ldst(const char *mn) {
  for (size_t i = 0; i < sizeof(ldst_names) / sizeof(*ldst_names); i++)
    if (mn[0] == ldst_names[i].name[0] && !strcmp(mn, ldst_names[i].name))
      return &ldst_names[i];
  return NULL;
}

// ロード・ストア
static bool assemble_ldst(const char *mn, char **ops, int n) {
  const LdStName *f = find_ldst(mn);
  if (f) {
    enc_ldst(f->suffix, f->load, f->unscaled, ops, n);
    return true;
  }
  if (MN_IS("ldp"))   { enc_ldstp(true, false, ops, n); return true; }
  if (MN_IS("stp"))   { enc_ldstp(false, false, ops, n); return true; }
  if (MN_IS("ldpsw")) { enc_ldstp(true, true, ops, n); return true; }
  if (!strncmp(mn, "ldxr", 4) || !strncmp(mn, "ldaxr", 5) || !strncmp(mn, "stxr", 4) ||
      !strncmp(mn, "stlxr", 5) || !strncmp(mn, "ldar", 4) || !strncmp(mn, "stlr", 4)) {
    enc_ldstx(mn, ops, n);
    return true;
  }
  return false;
}

// SIMD の論理演算（and、orr、eor、bic、orn の .8b/.16b）
static bool assemble_vlogic(const char *mn, char **ops, int n) {
  // SIMD の論理演算（and、orr、eor、bic、orn の .8b/.16b）
  if (n == 3 && (MN_IS("and") || MN_IS("orr") || MN_IS("eor") ||
                 MN_IS("bic") || MN_IS("orn"))) {
    Reg rd;
    if (parse_reg(ops[0], &rd) && rd.kind == RK_V) {
      Reg rn, rm;
      if (!parse_reg(ops[1], &rn) || !parse_reg(ops[2], &rm))
        asm_error("bad vector operands");
      uint32_t base = MN_IS("and") ? 0x0E201C00 : MN_IS("orr") ? 0x0EA01C00
                    : MN_IS("eor") ? 0x2E201C00 : MN_IS("bic") ? 0x0E601C00
                    : 0x0EE01C00;
      enc_vlogic(base, &rd, &rn, &rm);
      return true;
    }
  }
  return false;
}

// 足し算・引き算・論理演算・mov
static bool assemble_arith(const char *mn, char **ops, int n) {
  if (MN_IS("add"))  { enc_addsub(false, false, ops, n); return true; }
  if (MN_IS("adds")) { enc_addsub(false, true, ops, n); return true; }
  if (MN_IS("sub"))  { enc_addsub(true, false, ops, n); return true; }
  if (MN_IS("subs")) { enc_addsub(true, true, ops, n); return true; }
  if (MN_IS("cmp") || MN_IS("cmn")) {
    if (n < 2)
      asm_error("cmp needs 2 operands");
    Reg rn;
    if (!parse_reg(ops[0], &rn))
      asm_error("bad operand: '%s'", ops[0]);
    char *ops2[MAX_OPS + 1] = {is64(&rn) || rn.kind == RK_SP ? "xzr" : "wzr"};
    for (int i = 0; i < n; i++)
      ops2[i + 1] = ops[i];
    enc_addsub(mn[2] == 'p', true, ops2, n + 1);
    return true;
  }
  if (MN_IS("neg") || MN_IS("negs")) {
    Reg rd = need_gpr(ops[0]);
    char *ops2[MAX_OPS + 1] = {ops[0], is64(&rd) ? "xzr" : "wzr"};
    for (int i = 1; i < n; i++)
      ops2[i + 1] = ops[i];
    enc_addsub(true, mn[3] == 's', ops2, n + 1);
    return true;
  }
  if (MN_IS("and"))  { enc_logical(0, false, ops, n); return true; }
  if (MN_IS("orr"))  { enc_logical(1, false, ops, n); return true; }
  if (MN_IS("eor"))  { enc_logical(2, false, ops, n); return true; }
  if (MN_IS("ands")) { enc_logical(3, false, ops, n); return true; }
  if (MN_IS("bic"))  { enc_logical(0, true, ops, n); return true; }
  if (MN_IS("orn"))  { enc_logical(1, true, ops, n); return true; }
  if (MN_IS("eon"))  { enc_logical(2, true, ops, n); return true; }
  if (MN_IS("bics")) { enc_logical(3, true, ops, n); return true; }
  if (MN_IS("tst")) {
    Reg rn = need_gpr(ops[0]);
    Reg zr = {.kind = is64(&rn) ? RK_X : RK_W, .num = 31};
    enc_logical2(3, false, &zr, &rn, ops[1], n >= 3 ? ops[2] : NULL);
    return true;
  }
  if (MN_IS("mvn")) {
    Reg rd = need_gpr(ops[0]);
    Reg zr = {.kind = rd.kind, .num = 31};
    enc_logical2(1, true, &rd, &zr, ops[1], n >= 3 ? ops[2] : NULL);
    return true;
  }
  if (MN_IS("mov"))  { enc_mov(ops, n); return true; }
  if (MN_IS("movz")) { enc_movwide(2, ops, n); return true; }
  if (MN_IS("movn")) { enc_movwide(0, ops, n); return true; }
  if (MN_IS("movk")) { enc_movwide(3, ops, n); return true; }
  return false;
}

// シフトとビットの欄
static bool assemble_shift(const char *mn, char **ops, int n) {
  if (MN_IS("lsl")) { enc_shift(SH_LSL, ops, n); return true; }
  if (MN_IS("lsr")) { enc_shift(SH_LSR, ops, n); return true; }
  if (MN_IS("asr")) { enc_shift(SH_ASR, ops, n); return true; }
  if (MN_IS("ror")) { enc_shift(SH_ROR, ops, n); return true; }

  if (MN_IS("sxtb") || MN_IS("sxth") || MN_IS("sxtw") ||
      MN_IS("uxtb") || MN_IS("uxth")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    int imms = mn[3] == 'b' ? 7 : mn[3] == 'h' ? 15 : 31;
    emit_bitfield(mn[0] == 's' ? 0 : 2, &rd, &rn, 0, imms);
    return true;
  }
  if (MN_IS("sbfm") || MN_IS("bfm") || MN_IS("ubfm")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    emit_bitfield(mn[0] == 's' ? 0 : mn[0] == 'b' ? 1 : 2, &rd, &rn, parse_imm(ops[2]),
                  parse_imm(ops[3]));
    return true;
  }
  if (MN_IS("ubfx") || MN_IS("sbfx") || MN_IS("bfxil")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    int64_t lsb = parse_imm(ops[2]), w = parse_imm(ops[3]);
    emit_bitfield(mn[0] == 's' ? 0 : mn[0] == 'b' ? 1 : 2, &rd, &rn, lsb, lsb + w - 1);
    return true;
  }
  if (MN_IS("bfi") || MN_IS("ubfiz") || MN_IS("sbfiz")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    int64_t lsb = parse_imm(ops[2]), w = parse_imm(ops[3]);
    int width = reg_width(&rd);
    emit_bitfield(mn[0] == 's' ? 0 : mn[0] == 'b' ? 1 : 2, &rd, &rn, (width - lsb) % width, w - 1);
    return true;
  }
  return false;
}

// 掛け算・割り算・桁上がりつきの足し算・ビットを数える命令
static bool assemble_mul(const char *mn, char **ops, int n) {
  if (MN_IS("mul") || MN_IS("madd") || MN_IS("msub") || MN_IS("mneg")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    Reg ra = {.kind = rd.kind, .num = 31};
    if (n >= 4)
      ra = need_gpr(ops[3]);
    uint32_t o0 = MN_IS("msub") || MN_IS("mneg");
    emit32(sf_bit(&rd) | 0x1B000000 | (rm.num << 16) | (o0 << 15) | (ra.num << 10) |
           (rn.num << 5) | rd.num);
    return true;
  }
  if (MN_IS("smulh") || MN_IS("umulh")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    emit32((mn[0] == 'u' ? 0x9BC07C00 : 0x9B407C00) | (rm.num << 16) | (rn.num << 5) | rd.num);
    return true;
  }
  if (MN_IS("smull") || MN_IS("umull")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    emit32((mn[0] == 'u' ? 0x9BA07C00 : 0x9B207C00) | (rm.num << 16) | (rn.num << 5) | rd.num);
    return true;
  }
  // 32 ビットどうしの積を 64 ビットの値に足す・引く（C6.2 SMADDL・SMSUBL・UMADDL・UMSUBL。2026-12-22）
  if (MN_IS("smaddl") || MN_IS("umaddl") || MN_IS("smsubl") || MN_IS("umsubl")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]), ra = need_gpr(ops[3]);
    emit32((mn[0] == 'u' ? 0x9BA00000 : 0x9B200000) | (rm.num << 16) | ((uint32_t)(mn[2] == 's') << 15) |
           (ra.num << 10) | (rn.num << 5) | rd.num);
    return true;
  }
  if (MN_IS("udiv") || MN_IS("sdiv")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    emit_dp2(mn[0] == 'u' ? 2 : 3, &rd, &rn, &rm);
    return true;
  }
  // 桁上がりつきの足し算・引き算（C6.2.1 ADC など。2026-12-13、mbedTLS の bn_mul.h）。ngc Rd, Rm は sbc Rd, zr, Rm
  if (MN_IS("adc") || MN_IS("adcs") || MN_IS("sbc") || MN_IS("sbcs") || MN_IS("ngc") || MN_IS("ngcs")) {
    bool ng = mn[0] == 'n';
    Reg rd = need_gpr(ops[0]);
    Reg rn = ng ? rd : need_gpr(ops[1]), rm = need_gpr(ops[ng ? 1 : 2]);
    uint32_t sub = (mn[0] != 'a') ? 0x40000000 : 0;
    uint32_t setf = mn[3] == 's' ? 0x20000000 : 0;
    emit32(sf_bit(&rd) | 0x1A000000 | sub | setf | (rm.num << 16) | ((ng ? 31u : rn.num) << 5) | rd.num);
    return true;
  }
  if (MN_IS("lslv") || MN_IS("lsrv") || MN_IS("asrv") || MN_IS("rorv")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    emit_dp2(mn[1] == 's' ? (mn[2] == 'l' ? 8 : 9) : (mn[0] == 'a' ? 10 : 11), &rd, &rn, &rm);
    return true;
  }
  if (MN_IS("clz") || MN_IS("cls") || MN_IS("rbit") || MN_IS("rev") ||
      MN_IS("rev16") || MN_IS("rev32")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    uint32_t opc;
    if (MN_IS("rbit"))       opc = 0;
    else if (MN_IS("rev16")) opc = 1;
    else if (MN_IS("rev32")) opc = 2;
    else if (MN_IS("rev"))   opc = is64(&rd) ? 3 : 2;
    else if (MN_IS("clz"))   opc = 4;
    else                           opc = 5;
    emit32(sf_bit(&rd) | 0x5AC00000 | (opc << 10) | (rn.num << 5) | rd.num);
    return true;
  }
  return false;
}

// 条件つき選択・条件つき比較
static bool assemble_condsel(const char *mn, char **ops, int n) {
  if (MN_IS("csel") || MN_IS("csinc") || MN_IS("csinv") || MN_IS("csneg")) {
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]), rm = need_gpr(ops[2]);
    uint32_t op = MN_IS("csinv") || MN_IS("csneg");
    uint32_t op2 = MN_IS("csinc") || MN_IS("csneg");
    emit_condsel(op, op2, &rd, &rn, &rm, need_cond(ops[3]));
    return true;
  }
  if (MN_IS("cset") || MN_IS("csetm")) {
    Reg rd = need_gpr(ops[0]);
    Reg zr = {.kind = rd.kind, .num = 31};
    emit_condsel(mn[4] == 'm', mn[4] != 'm', &rd, &zr, &zr, need_cond(ops[1]) ^ 1);
    return true;
  }
  if (MN_IS("ccmp") || MN_IS("ccmn")) {
    // ccmp Rn, Rm|#imm5, #nzcv, cond
    if (n != 4)
      asm_error("expected 4 operands");
    Reg rn = need_gpr(ops[0]);
    Reg rm;
    uint32_t insn = (is64(&rn) ? 0x80000000 : 0) | (MN_IS("ccmp") ? 0x7A400000 : 0x3A400000);
    if (parse_reg(ops[1], &rm)) {
      if (!is_gpr(&rm) || is64(&rm) != is64(&rn))
        asm_error("bad register: '%s'", ops[1]);
      insn |= rm.num << 16;
    } else {
      int64_t imm = parse_imm(ops[1]);
      if (imm < 0 || imm > 31)
        asm_error("immediate out of range");
      insn |= 0x800 | (uint32_t)imm << 16;
    }
    int64_t nzcv = parse_imm(ops[2]);
    if (nzcv < 0 || nzcv > 15)
      asm_error("bad nzcv");
    emit32(insn | (need_cond(ops[3]) << 12) | (rn.num << 5) | (uint32_t)nzcv);
    return true;
  }
  if (MN_IS("cinc") || MN_IS("cinv") || MN_IS("cneg")) {
    // cinc = csinc（op 0、op2 1）、cinv = csinv（1、0）、cneg = csneg（1、1）
    Reg rd = need_gpr(ops[0]), rn = need_gpr(ops[1]);
    uint32_t op = strcmp(mn, "cinc") != 0;
    uint32_t op2 = strcmp(mn, "cinv") != 0;
    emit_condsel(op, op2, &rd, &rn, &rn, need_cond(ops[2]) ^ 1);
    return true;
  }
  return false;
}

// 分岐
static bool assemble_branch(const char *mn, char **ops, int n) {
  if (MN_IS("b") && n == 1)  { enc_branch(FX_B26, 0x14000000, ops[0]); return true; }
  if (MN_IS("bl") && n == 1) { enc_branch(FX_CALL26, 0x94000000, ops[0]); return true; }
  if (!strncmp(mn, "b.", 2) && n == 1) {
    int c = parse_cond(mn + 2);
    if (c < 0)
      asm_error("unknown condition '%s'", mn + 2);
    enc_branch(FX_COND19, 0x54000000 | c, ops[0]);
    return true;
  }
  if (MN_IS("cbz") || MN_IS("cbnz")) {
    Reg rt = need_gpr(ops[0]);
    enc_branch(FX_COND19, sf_bit(&rt) | (mn[2] == 'n' ? 0x35000000 : 0x34000000) | rt.num, ops[1]);
    return true;
  }
  if (MN_IS("tbz") || MN_IS("tbnz")) {
    Reg rt = need_gpr(ops[0]);
    int64_t bit = parse_imm(ops[1]);
    if (bit < 0 || bit >= reg_width(&rt))
      asm_error("bit number out of range");
    enc_branch(FX_TST14,
               ((uint32_t)(bit >> 5) << 31) | (mn[2] == 'n' ? 0x37000000 : 0x36000000) |
                 ((uint32_t)(bit & 31) << 19) | rt.num,
               ops[2]);
    return true;
  }
  if (MN_IS("br") || MN_IS("blr") || MN_IS("ret")) {
    Reg rn = {.kind = RK_X, .num = 30};
    if (n >= 1)
      rn = need_gpr(ops[0]);
    uint32_t base = MN_IS("br") ? 0xD61F0000 : MN_IS("blr") ? 0xD63F0000 : 0xD65F0000;
    emit32(base | (rn.num << 5));
    return true;
  }
  return false;
}

// adr・adrp
static bool assemble_adr(const char *mn, char **ops, int n) {
  if (MN_IS("adr") || MN_IS("adrp")) {
    Reg rd = need_gpr(ops[0]);
    RelExpr re = parse_relexpr(ops[1]);
    if (!re.e.sym)
      asm_error("adr/adrp needs a symbol");
    if (mn[3] == 'p') {
      if (!re.mod[0] || !strcmp(re.mod, "pg_hi21"))
        asm_add_fixup(FX_ADRP, 0, true, re.e.sym, re.e.val);
      else if (!strcmp(re.mod, "got"))
        asm_add_fixup(FX_OTHER, R_ADR_GOT_PAGE, false, re.e.sym, re.e.val);
      else if (!strcmp(re.mod, "gottprel"))
        asm_add_fixup(FX_OTHER, R_TLSIE_ADR_GOTTPREL_PAGE21, false, re.e.sym, re.e.val);
      else if (!strcmp(re.mod, "tlsdesc"))
        asm_add_fixup(FX_OTHER, R_TLSDESC_ADR_PAGE21, false, re.e.sym, re.e.val);
      else
        asm_error("unsupported relocation for adrp: ':%s:'", re.mod);
      emit32(0x90000000 | rd.num);
      return true;
    }
    if (re.mod[0])
      asm_error("unsupported relocation for adr");
    asm_add_fixup(FX_ADR21, 0, true, re.e.sym, re.e.val);
    emit32(0x10000000 | rd.num);
    return true;
  }
  return false;
}

// システムの命令
static bool assemble_system(const char *mn, char **ops, int n) {
  if (MN_IS("nop"))   { emit32(0xD503201F); return true; }
  if (MN_IS("yield")) { emit32(0xD503203F); return true; }
  if (MN_IS("wfe"))   { emit32(0xD503205F); return true; }
  if (MN_IS("wfi"))   { emit32(0xD503207F); return true; }
  if (MN_IS("sev"))   { emit32(0xD503209F); return true; }
  if (MN_IS("sevl"))  { emit32(0xD50320BF); return true; }
  if (MN_IS("eret"))  { emit32(0xD69F03E0); return true; }
  if (MN_IS("clrex")) { emit32(0xD503305F | ((n ? parse_imm(ops[0]) : 15) << 8)); return true; }
  if (MN_IS("dmb"))   { emit32(0xD50330BF | (parse_barrier(n ? ops[0] : "") << 8)); return true; }
  if (MN_IS("dsb"))   { emit32(0xD503309F | (parse_barrier(n ? ops[0] : "") << 8)); return true; }
  if (MN_IS("isb"))   { emit32(0xD50330DF | (parse_barrier(n ? ops[0] : "") << 8)); return true; }
  if (MN_IS("svc") || MN_IS("hvc") || MN_IS("smc") || MN_IS("brk") ||
      MN_IS("hlt")) {
    int64_t imm = n ? parse_imm(ops[0]) : 0;
    uint32_t base = MN_IS("svc") ? 0xD4000001 : MN_IS("hvc") ? 0xD4000002
                  : MN_IS("smc") ? 0xD4000003 : MN_IS("brk") ? 0xD4200000 : 0xD4400000;
    emit32(base | ((uint32_t)(imm & 0xFFFF) << 5));
    return true;
  }
  if (MN_IS("tlbi") || MN_IS("ic") || MN_IS("dc") || MN_IS("at")) {
    // SYS #op1, Cn, Cm, #op2, Xt の別名（出典: ARM DDI 0487 C5.3 の TLBI・IC・DC・AT）
    const SysOp *op = find_sysop(mn, ops[0]);
    if (!op)
      asm_error("unknown operation '%s %s'", mn, n ? ops[0] : "");
    int rt = 31;
    if (op->has_rt) {
      if (n < 2)
        asm_error("'%s %s' needs a register", mn, op->name);
      rt = need_gpr(ops[1]).num;
    } else if (n >= 2) {
      asm_error("'%s %s' takes no register", mn, op->name);
    }
    emit32(0xD5080000 | (op->op1 << 16) | (op->crn << 12) | (op->crm << 8) | (op->op2 << 5) | rt);
    return true;
  }
  if (MN_IS("mrs")) {
    Reg rt = need_gpr(ops[0]);
    emit32(0xD5200000 | parse_sysreg(ops[1]) | rt.num); // L = 1
    return true;
  }
  if (MN_IS("msr")) {
    const char *name = skip_space(ops[0]);
    if (!strcasecmp(name, "daifset") || !strcasecmp(name, "daifclr") ||
        !strcasecmp(name, "spsel")) {
      int64_t imm = parse_imm(ops[1]);
      uint32_t op1op2 = !strcasecmp(name, "daifset") ? 0x30C0 /* op1=3 op2=6 */
                      : !strcasecmp(name, "daifclr") ? 0x30E0 : 0x00A0;
      emit32(0xD500401F | (op1op2 & 0x7000) << 4 | (op1op2 & 0xE0) | ((uint32_t)imm << 8));
      return true;
    }
    Reg rt = need_gpr(ops[1]);
    emit32(0xD5000000 | parse_sysreg(ops[0]) | rt.num); // L = 0
    return true;
  }
  return false;
}

// 浮動小数点
static bool assemble_fp(const char *mn, char **ops, int n) {
  if (MN_IS("fmul"))   { enc_fp2(0, ops, n); return true; }
  if (MN_IS("fdiv"))   { enc_fp2(1, ops, n); return true; }
  if (MN_IS("fadd"))   { enc_fp2(2, ops, n); return true; }
  if (MN_IS("fsub"))   { enc_fp2(3, ops, n); return true; }
  if (MN_IS("fmax"))   { enc_fp2(4, ops, n); return true; }
  if (MN_IS("fmin"))   { enc_fp2(5, ops, n); return true; }
  if (MN_IS("fmaxnm")) { enc_fp2(6, ops, n); return true; }
  if (MN_IS("fminnm")) { enc_fp2(7, ops, n); return true; }
  if (MN_IS("fnmul"))  { enc_fp2(8, ops, n); return true; }
  if (MN_IS("fabs"))   { enc_fp1(1, ops, n); return true; }
  if (MN_IS("fneg"))   { enc_fp1(2, ops, n); return true; }
  if (MN_IS("fsqrt"))  { enc_fp1(3, ops, n); return true; }
  if (MN_IS("frintn")) { enc_fp1(8, ops, n); return true; }
  if (MN_IS("frintp")) { enc_fp1(9, ops, n); return true; }
  if (MN_IS("frintm")) { enc_fp1(10, ops, n); return true; }
  if (MN_IS("frintz")) { enc_fp1(11, ops, n); return true; }
  if (MN_IS("frinta")) { enc_fp1(12, ops, n); return true; }
  if (MN_IS("frintx")) { enc_fp1(14, ops, n); return true; }
  if (MN_IS("frinti")) { enc_fp1(15, ops, n); return true; }
  if (MN_IS("fmadd") || MN_IS("fmsub") || MN_IS("fnmadd") || MN_IS("fnmsub")) {
    Reg rd = need_fpr(ops[0]), rn = need_fpr(ops[1]), rm = need_fpr(ops[2]), ra = need_fpr(ops[3]);
    uint32_t o1 = mn[1] == 'n', o0 = mn[strlen(mn) - 3] == 's';
    emit32(0x1F000000 | (fp_type(&rd) << 22) | (o1 << 21) | (rm.num << 16) | (o0 << 15) |
           (ra.num << 10) | (rn.num << 5) | rd.num);
    return true;
  }
  if (MN_IS("fcsel")) {     // C7.2 FCSEL (scalar)
    Reg rd = need_fpr(ops[0]), rn = need_fpr(ops[1]), rm = need_fpr(ops[2]);
    emit32(0x1E200C00 | (fp_type(&rd) << 22) | (rm.num << 16) | ((uint32_t)need_cond(ops[3]) << 12) | (rn.num << 5) |
           rd.num);
    return true;
  }
  if (MN_IS("fcmp"))   { enc_fcmp(false, ops, n); return true; }
  if (MN_IS("fcmpe"))  { enc_fcmp(true, ops, n); return true; }
  if (MN_IS("fcvt"))   { enc_fcvt(ops, n); return true; }
  if (MN_IS("fmov"))   { enc_fmov(ops, n); return true; }
  if (MN_IS("scvtf"))  { enc_fcvt_int(0, 2, false, ops, n); return true; }
  if (MN_IS("ucvtf"))  { enc_fcvt_int(0, 3, false, ops, n); return true; }
  if (MN_IS("fcvtzs")) { enc_fcvt_int(3, 0, true, ops, n); return true; }
  if (MN_IS("fcvtzu")) { enc_fcvt_int(3, 1, true, ops, n); return true; }
  if (MN_IS("fcvtns")) { enc_fcvt_int(0, 0, true, ops, n); return true; }
  if (MN_IS("fcvtnu")) { enc_fcvt_int(0, 1, true, ops, n); return true; }
  if (MN_IS("fcvtps")) { enc_fcvt_int(1, 0, true, ops, n); return true; }
  if (MN_IS("fcvtpu")) { enc_fcvt_int(1, 1, true, ops, n); return true; }
  if (MN_IS("fcvtms")) { enc_fcvt_int(2, 0, true, ops, n); return true; }
  if (MN_IS("fcvtmu")) { enc_fcvt_int(2, 1, true, ops, n); return true; }
  if (MN_IS("fcvtas")) { enc_fcvt_int(0, 4, true, ops, n); return true; }
  if (MN_IS("fcvtau")) { enc_fcvt_int(0, 5, true, ops, n); return true; }
  if (MN_IS("movi"))   { enc_movi(ops, n); return true; }
  if (MN_IS("ins") || MN_IS("umov")) { enc_mov(ops, n); return true; }
  return false;
}

void assemble_insn(char *mn, char **ops, int n) {
  for (char *p = mn; *p; p++)
    *p = Tolower(*p);

  // よく出る命令は先に（NEON の判定と、長い判定の連なりを通らない。どれも NEON の判定・連なりの前のほうでは
  // 扱わない名前なので、結果は同じ。2026-11-15）
  switch (mn[0]) {
  case 'm':
    if (MN_IS("mov"))  { enc_mov(ops, n); return; }
    if (MN_IS("movz")) { enc_movwide(2, ops, n); return; }
    break;
  case 'l':
  case 's':
    if (assemble_ldst(mn, ops, n))
      return;
    break;
  case 'b':
    if (MN_IS("bl") && n == 1) { enc_branch(FX_CALL26, 0x94000000, ops[0]); return; }
    if (MN_IS("b") && n == 1)  { enc_branch(FX_B26, 0x14000000, ops[0]); return; }
    break;
  }

  if (assemble_neon(mn, ops, n) || assemble_vlogic(mn, ops, n) || assemble_arith(mn, ops, n) ||
      assemble_shift(mn, ops, n) || assemble_mul(mn, ops, n) || assemble_condsel(mn, ops, n) ||
      assemble_branch(mn, ops, n) || assemble_adr(mn, ops, n) || assemble_ldst(mn, ops, n) ||
      assemble_system(mn, ops, n) || assemble_fp(mn, ops, n))
    return;
  asm_error("unknown instruction '%s'", mn);
}

//
// アセンブラ指示
//
TLS AsmSection *asm_prev_sect;
