// 内蔵アセンブラ: 浮動小数点・SIMD の命令と mov

#include "../asm_int.h"

//
// 浮動小数点・SIMD
//
uint32_t fp_type(Reg *r) {
  switch (r->kind) {
  case RK_S: return 0;
  case RK_D: return 1;
  case RK_H: return 3;
  default:   asm_error("expected a floating-point register (s, d, h)");
  }
}

// 整数と浮動小数点の変換・転送。rmode、opcode は Arm ARM C4.1.96 節の表
static void emit_fpint(Reg *gp, Reg *fp, uint32_t type, uint32_t rmode, uint32_t opcode,
                       bool gp_is_dest) {
  uint32_t rd = gp_is_dest ? gp->num : fp->num;
  uint32_t rn = gp_is_dest ? fp->num : gp->num;
  emit32(sf_bit(gp) | 0x1E200000 | (type << 22) | (rmode << 19) | (opcode << 16) | (rn << 5) | rd);
}

void enc_fcvt_int(uint32_t rmode, uint32_t opcode, bool to_int, char **ops, int n) {
  if (n == 3 && (to_int ? rmode == 3 : true)) {   // 固定小数点（C7.2 FCVTZS・SCVTF (scalar, fixed-point)）: scale = 64 - fbits
    Reg gp = need_gpr(ops[to_int ? 0 : 1]), fp = need_fpr(ops[to_int ? 1 : 0]);
    int64_t fbits = parse_imm(ops[2]);
    if (fbits < 1 || fbits > (sf_bit(&gp) ? 64 : 32))
      asm_error("fraction bits out of range: '%s'", ops[2]);
    emit32(sf_bit(&gp) | 0x1E000000 | (fp_type(&fp) << 22) | (rmode << 19) | (opcode << 16) | ((uint32_t)(64 - fbits) << 10) |
           ((to_int ? fp.num : gp.num) << 5) | (to_int ? gp.num : fp.num));
    return;
  }
  if (n != 2)
    asm_error("needs 2 operands");
  if (to_int) {
    Reg rd = need_gpr(ops[0]);
    Reg rn = need_fpr(ops[1]);
    emit_fpint(&rd, &rn, fp_type(&rn), rmode, opcode, true);
  } else {
    Reg rd = need_fpr(ops[0]);
    Reg rn = need_gpr(ops[1]);
    emit_fpint(&rn, &rd, fp_type(&rd), rmode, opcode, false);
  }
}

void enc_fmov(char **ops, int n) {
  if (n != 2)
    asm_error("fmov needs 2 operands");
  Reg rd, rn;
  if (!parse_reg(ops[0], &rd))
    asm_error("bad operand: '%s'", ops[0]);
  if (!parse_reg(ops[1], &rn)) {
    // fmov d0, #imm（浮動小数点の 8 ビット即値）
    double v = strtod(skip_space(ops[1])[0] == '#' ? skip_space(ops[1]) + 1 : ops[1], NULL);
    for (uint32_t imm8 = 0; imm8 < 256; imm8++) {
      // VFPExpandImm: sign、exp（3 ビット）、frac（4 ビット）
      int sign = imm8 >> 7, b = (imm8 >> 6) & 1, cd = (imm8 >> 4) & 3, frac = imm8 & 15;
      int exp = ((!b) << 2 | cd) - 3;
      double f = (1.0 + frac / 16.0) * (exp >= 0 ? (double)(1 << exp) : 1.0 / (1 << -exp));
      if (sign)
        f = -f;
      if (f == v) {
        emit32(0x1E201000 | (fp_type(&rd) << 22) | (imm8 << 13) | rd.num);
        return;
      }
    }
    asm_error("floating-point immediate cannot be encoded: '%s'", ops[1]);
  }
  if (is_gpr(&rd) && rn.kind == RK_VE) {
    // fmov x0, v0.d[1]
    emit_fpint(&rd, &rn, 2, 1, 6, true);
    return;
  }
  if (rd.kind == RK_VE && is_gpr(&rn)) {
    emit_fpint(&rn, &rd, 2, 1, 7, false);
    return;
  }
  if (is_gpr(&rd)) {
    Reg f = need_fpr(ops[1]);
    emit_fpint(&rd, &f, fp_type(&f), 0, 6, true);
    return;
  }
  if (is_gpr(&rn)) {
    Reg f = need_fpr(ops[0]);
    emit_fpint(&rn, &f, fp_type(&f), 0, 7, false);
    return;
  }
  Reg a = need_fpr(ops[0]), b = need_fpr(ops[1]);
  emit32(0x1E204000 | (fp_type(&b) << 22) | (b.num << 5) | a.num);
}

void enc_fcmp(bool e, char **ops, int n) {
  if (n != 2)
    asm_error("fcmp needs 2 operands");
  Reg rn = need_fpr(ops[0]);
  Reg rm;
  uint32_t opc = e ? 0x10 : 0;
  if (parse_reg(ops[1], &rm)) {
    emit32(0x1E202000 | (fp_type(&rn) << 22) | (rm.num << 16) | (rn.num << 5) | opc);
    return;
  }
  // fcmp s0, #0.0
  emit32(0x1E202000 | (fp_type(&rn) << 22) | (rn.num << 5) | opc | 8);
}

static uint32_t vec_q(Reg *r) {
  if (!strcmp(r->arr, "16b") || !strcmp(r->arr, "8h") || !strcmp(r->arr, "4s") ||
      !strcmp(r->arr, "2d"))
    return 1;
  if (!strcmp(r->arr, "8b") || !strcmp(r->arr, "4h") || !strcmp(r->arr, "2s") ||
      !strcmp(r->arr, "1d"))
    return 0;
  asm_error("bad vector arrangement '%s'", r->arr);
}

// SIMD の論理演算（and、orr、eor、bic、orn の .8b/.16b）
void enc_vlogic(uint32_t base, Reg *rd, Reg *rn, Reg *rm) {
  emit32(base | (vec_q(rd) << 30) | (rm->num << 16) | (rn->num << 5) | rd->num);
}

static uint32_t elem_imm5(Reg *r) {
  switch (r->arr[0]) {
  case 'b': return (r->index << 1) | 1;
  case 'h': return (r->index << 2) | 2;
  case 's': return (r->index << 3) | 4;
  case 'd': return (r->index << 4) | 8;
  }
  asm_error("bad vector element");
}

void enc_movi(char **ops, int n) {
  Reg rd;
  if (n != 2 || !parse_reg(ops[0], &rd))
    asm_error("bad movi");
  int64_t imm = parse_imm(ops[1]);
  if (rd.kind == RK_V && !strcmp(rd.arr, "2d") && imm == 0) {
    emit32(0x6F00E400 | rd.num);
    return;
  }
  if (rd.kind == RK_D && imm == 0) {
    emit32(0x2F00E400 | rd.num);
    return;
  }
  if (rd.kind == RK_V && (!strcmp(rd.arr, "16b") || !strcmp(rd.arr, "8b")) && imm >= 0 &&
      imm <= 255) {
    emit32(0x0F00E400 | (vec_q(&rd) << 30) | ((uint32_t)(imm >> 5) << 16) |
           ((uint32_t)(imm & 31) << 5) | rd.num);
    return;
  }
  asm_error("unsupported movi form");
}

//
// mov とその他の別名
//
void enc_mov(char **ops, int n) {
  if (n != 2)
    asm_error("mov needs 2 operands");
  Reg rd, rn;
  if (!parse_reg(ops[0], &rd))
    asm_error("bad operand: '%s'", ops[0]);

  if (rd.kind == RK_V || rd.kind == RK_VE || (parse_reg(ops[1], &rn) && (rn.kind == RK_V || rn.kind == RK_VE))) {
    if (!parse_reg(ops[1], &rn))
      asm_error("bad operand: '%s'", ops[1]);
    if (rd.kind == RK_V && rn.kind == RK_V) {
      enc_vlogic(0x0EA01C00, &rd, &rn, &rn); // orr
      return;
    }
    if (rd.kind == RK_VE && is_gpr(&rn)) {
      emit32(0x4E001C00 | (elem_imm5(&rd) << 16) | (rn.num << 5) | rd.num); // ins
      return;
    }
    if (is_gpr(&rd) && rn.kind == RK_VE) {
      uint32_t q = rn.arr[0] == 'd';
      emit32(0x0E003C00 | (q << 30) | (elem_imm5(&rn) << 16) | (rn.num << 5) | rd.num); // umov
      return;
    }
    if (rd.kind == RK_VE && rn.kind == RK_VE) {
      // ins（要素から要素）
      uint32_t imm5 = elem_imm5(&rd);
      int sz = ctz32(imm5);
      uint32_t imm4 = (uint32_t)rn.index << sz;
      emit32(0x6E000400 | (imm5 << 16) | (imm4 << 11) | (rn.num << 5) | rd.num);
      return;
    }
    asm_error("unsupported vector mov");
  }

  if (!is_gpr_or_sp(&rd))
    asm_error("bad mov destination");
  if (parse_reg(ops[1], &rn)) {
    if (!is_gpr_or_sp(&rn))
      asm_error("bad mov source");
    if (rd.kind == RK_SP || rn.kind == RK_SP || rd.kind == RK_WSP || rn.kind == RK_WSP) {
      // add Rd, Rn, #0
      emit32(sf_bit(&rd) | 0x11000000 | (rn.num << 5) | rd.num);
      return;
    }
    // orr Rd, zr, Rm
    emit32(sf_bit(&rd) | 0x2A000000 | (rn.num << 16) | (31 << 5) | rd.num);
    return;
  }
  enc_mov_imm(&rd, parse_imm(ops[1]));
}

//
// 命令の振り分け
//

// SIMD（Advanced SIMD）のうち、picolibc の memcpy.S・strlen.S などが使うもの。
// 形式は ARM DDI 0487 C4.1.7x（Advanced SIMD three same、two-register misc、shift by immediate、
// copy、load/store multiple structures）。GNU as と同じ結果（test-a64/asm/neon.asm）

// 要素の大きさ（size フィールド）: b=0、h=1、s=2、d=3
static uint32_t vec_size(Reg *r) {
  size_t n = strlen(r->arr);
  switch (n ? r->arr[n - 1] : 0) {
  case 'b': return 0;
  case 'h': return 1;
  case 's': return 2;
  case 'd': return 3;
  }
  asm_error("bad vector arrangement '%s'", r->arr);
}

static Reg need_vec(const char *s) {
  Reg r;
  if (!parse_reg(s, &r) || r.kind != RK_V || !r.arr[0])
    asm_error("expected a vector register: '%s'", s);
  return r;
}

// Vd.T, Vn.T, Vm.T（three same）。base は U と opcode を含む
static void enc_v3same(uint32_t base, bool has_size, char **ops, int n) {
  if (n != 3)
    asm_error("expected 3 operands");
  Reg rd = need_vec(ops[0]), rn = need_vec(ops[1]), rm = need_vec(ops[2]);
  uint32_t size = has_size ? vec_size(&rd) << 22 : 0;
  emit32(base | (vec_q(&rd) << 30) | size | (rm.num << 16) | (rn.num << 5) | rd.num);
}

static bool is_zero_operand(const char *s) {
  s = skip_space(s);
  if (*s == '#')
    s = skip_space(s + 1);
  return !strcmp(s, "0") || !strcmp(s, "0x0") || !strcmp(s, "0.0");
}

// { Vt.T, ... } を ops[*i] から読む（'}' までのオペランドをつないでから分ける）。レジスタの数を返す
static int parse_vec_list(char **ops, int n, int *i, Reg *first) {
  char buf[256] = "";
  for (;;) {
    if (*i >= n)
      asm_error("expected '}'");
    if (buf[0])
      strncat(buf, ",", sizeof(buf) - strlen(buf) - 1);
    strncat(buf, ops[*i], sizeof(buf) - strlen(buf) - 1);
    (*i)++;
    if (strchr(buf, '}'))
      break;
  }
  char *p = (char *)skip_space(buf);
  if (*p != '{')
    asm_error("expected a register list: '%s'", buf);
  p++;
  *strchr(p, '}') = '\0';
  int count = 0, prev = -1;
  for (char *tok = strtok(p, ","); tok; tok = strtok(NULL, ",")) {
    char *e = tok + strlen(tok);
    while (e > tok && (e[-1] == ' ' || e[-1] == '\t'))
      *--e = '\0';
    char *dash = strchr(tok, '-');
    if (dash) {
      // { v0.16b-v3.16b }
      *dash = '\0';
      Reg a = need_vec(tok), b = need_vec(dash + 1);
      if (count == 0)
        *first = a;
      count += (b.num - a.num + 32) % 32 + 1;
      prev = b.num;
      continue;
    }
    Reg r = need_vec(tok);
    if (count == 0)
      *first = r;
    else if (r.num != (prev + 1) % 32)
      asm_error("register list must be consecutive");
    prev = r.num;
    count++;
  }
  if (count < 1 || count > 4)
    asm_error("bad register list");
  return count;
}

// ld1〜ld4・st1〜st4（multiple structures）。st は、1 つおき・2 つおきに並べて読み書きする数（ld1 は 1）
static void enc_ldst1(bool is_load, int st, char **ops, int n) {
  int i = 0;
  Reg rt;
  int count = parse_vec_list(ops, n, &i, &rt);
  if (i >= n)
    asm_error("expected an address");
  Mem m;
  if (!parse_mem(ops[i], &m) || m.mode != AM_OFFSET || m.imm)
    asm_error("bad address: '%s'", ops[i]);
  i++;
  static const uint32_t opcodes[] = {0, 7, 10, 6, 2}, opst[] = {0, 0, 8, 4, 0};
  if (st > 1 && count != st)
    asm_error("bad register list");
  uint32_t q = vec_q(&rt);
  uint32_t insn = (is_load ? 0x0C400000 : 0x0C000000) | (q << 30) | ((st > 1 ? opst[st] : opcodes[count]) << 12) |
                  (vec_size(&rt) << 10) | (m.base.num << 5) | rt.num;
  if (i < n) {
    // 後置インデックス（即値は転送する大きさと同じ、またはレジスタ）
    Reg rm;
    if (parse_reg(ops[i], &rm) && rm.kind == RK_X) {
      insn |= 0x00800000 | (rm.num << 16);
    } else {
      int64_t imm = parse_imm(ops[i]);
      if (imm != count * (q ? 16 : 8))
        asm_error("bad post-index amount");
      insn |= 0x00800000 | (31 << 16);
    }
  }
  emit32(insn);
}

// 戻り値: 処理したら true
bool assemble_neon(const char *mn, char **ops, int n) {
  static const struct {
    const char *name;
    uint32_t base;
    bool has_size;
  } same[] = {
    {"addp", 0x0E20BC00, true},  {"cmeq", 0x2E208C00, true},  {"cmhs", 0x2E203C00, true},
    {"cmhi", 0x2E203400, true},  {"cmgt", 0x0E203400, true},  {"cmge", 0x0E203C00, true},
    {"umaxp", 0x2E20A400, true}, {"uminp", 0x2E20AC00, true}, {"umax", 0x2E206400, true},
    {"umin", 0x2E206C00, true},  {"bsl", 0x2E601C00, false},  {"bit", 0x2EA01C00, false},
    {"bif", 0x2EE01C00, false},  {"uzp1", 0x0E001800, true},  {"uzp2", 0x0E005800, true},
    {"uhadd", 0x2E200400, true}, {"urhadd", 0x2E201400, true},
  };

  // 最初のオペランドがベクトル（v0.16b など）か。名前が合ったときだけ読み解く（どの命令もここを通るので、
  // 前は毎回 parse_reg を呼んでいた。2026-11-15）
  Reg r0;
#define VEC0() (n >= 1 && parse_reg(ops[0], &r0) && r0.kind == RK_V && r0.arr[0])

  // 浮動小数点（要素は s か d。大きさは bit 22）と、整数の掛け算・積和、1 入力のもの（ベクトル化 ir_vec.c が使う。2026-12-23）
  static const struct {
    const char *name;
    uint32_t base;
    uint8_t nop;      // オペランドの数
    uint8_t el;       // 1: 浮動小数点（s・d）、2: 整数（b・h・s）、3: 整数（b・h・s・d）、4: ビット（b だけ）
  } vec[] = {
    {"fadd", 0x0E20D400, 3, 1}, {"fsub", 0x0EA0D400, 3, 1}, {"fmul", 0x2E20DC00, 3, 1}, {"fdiv", 0x2E20FC00, 3, 1},
    {"fmla", 0x0E20CC00, 3, 1}, {"fmls", 0x0EA0CC00, 3, 1}, {"fneg", 0x2EA0F800, 2, 1}, {"mul", 0x0E209C00, 3, 2},
    {"mla", 0x0E209400, 3, 2},  {"mls", 0x2E209400, 3, 2},  {"neg", 0x2E20B800, 2, 3},  {"mvn", 0x2E205800, 2, 4},
    {"fcmeq", 0x0E20E400, 3, 1}, {"fcmge", 0x2E20E400, 3, 1}, {"fcmgt", 0x2EA0E400, 3, 1},
    {"smax", 0x0E206400, 3, 2}, {"smin", 0x0E206C00, 3, 2}, {"scvtf", 0x0E21D800, 2, 1}, {"ucvtf", 0x2E21D800, 2, 1},
    {"fcvtzs", 0x0EA1B800, 2, 1}, {"fcvtzu", 0x2EA1B800, 2, 1},
  };
  if (mn[0] == 'f' || mn[0] == 'm' || mn[0] == 'n' || mn[0] == 's' || mn[0] == 'u')
    for (size_t i = 0; i < sizeof(vec) / sizeof(*vec); i++) {
      if (strcmp(mn, vec[i].name) || !VEC0())
        continue;
      if (n != vec[i].nop)
        asm_error("'%s' needs %d operands", mn, vec[i].nop);
      Reg rn = need_vec(ops[1]), rm = {0};
      if (n == 3)
        rm = need_vec(ops[2]);
      if (strcmp(rn.arr, r0.arr) || (n == 3 && strcmp(rm.arr, r0.arr)))
        asm_error("'%s' needs the same arrangement for all operands", mn);
      uint32_t sz = vec_size(&r0), q = vec_q(&r0);
      if ((vec[i].el == 1 && sz < 2) || (vec[i].el == 2 && sz == 3) || (vec[i].el == 4 && sz) || (sz == 3 && !q))
        asm_error("bad arrangement '%s' for '%s'", r0.arr, mn);
      if (vec[i].el == 1)
        sz &= 1;
      emit32(vec[i].base | (q << 30) | (sz << 22) | (rm.num << 16) | (rn.num << 5) | r0.num);
      return true;
    }

  // 要素をまとめて 1 つに（addv s0, v1.4s など）
  static const struct {
    const char *name;
    uint32_t base;
  } across[] = {{"addv", 0x0E31B800}, {"smaxv", 0x0E30A800}, {"sminv", 0x0E31A800}, {"umaxv", 0x2E30A800}, {"uminv", 0x2E31A800}};
  if (mn[strlen(mn) - 1] == 'v' && n == 2)
    for (size_t i = 0; i < sizeof(across) / sizeof(*across); i++) {
      if (strcmp(mn, across[i].name))
        continue;
      Reg rn = need_vec(ops[1]);
      uint32_t sz = vec_size(&rn), q = vec_q(&rn);
      if (!parse_reg(ops[0], &r0) || r0.kind != (sz == 0 ? RK_B : sz == 1 ? RK_H : RK_S) || sz == 3 || (sz == 2 && !q))
        asm_error("bad operands for '%s'", mn);
      emit32(across[i].base | (q << 30) | (sz << 22) | (rn.num << 5) | r0.num);
      return true;
    }

  // ずらす量が即値のもの（ushll・sshll は倍の幅に広げてから左へ。2 の付いたものは上の半分から）
  static const struct {
    const char *name;
    uint32_t base;
    uint8_t kind;     // 0: 右、1: 左、2: 広げて左
  } shifts[] = {{"ushr", 0x2F000400, 0}, {"sshr", 0x0F000400, 0}, {"shl", 0x0F005400, 1}, {"ushll", 0x2F00A400, 2},
            {"sshll", 0x0F00A400, 2}, {"ushll2", 0x2F00A400, 2}, {"sshll2", 0x0F00A400, 2}};
  if ((mn[0] == 'u' || mn[0] == 's') && mn[1] != 'x')
    for (size_t i = 0; i < sizeof(shifts) / sizeof(*shifts); i++) {
      if (strcmp(mn, shifts[i].name) || !VEC0())
        continue;
      if (n != 3)
        asm_error("'%s' needs 3 operands", mn);
      Reg rn = need_vec(ops[1]);
      uint32_t sz = vec_size(&rn), q = vec_q(&rn);
      int esize = 8 << sz;
      int64_t k = parse_imm(ops[2]);
      if (shifts[i].kind == 2 ? sz == 3 || vec_size(&r0) != sz + 1 || !vec_q(&r0) || q != (mn[5] == '2') : strcmp(rn.arr, r0.arr))
        asm_error("bad arrangement for '%s'", mn);
      if (shifts[i].kind ? k < 0 || k >= esize : k < 1 || k > esize)
        asm_error("shift amount out of range");
      uint32_t immhb = shifts[i].kind ? esize + (uint32_t)k : 2 * esize - (uint32_t)k;
      emit32(shifts[i].base | (q << 30) | (immhb << 16) | (rn.num << 5) | r0.num);
      return true;
    }
  // 隣どうしを足して倍の幅に
  static const struct {
    const char *name;
    uint32_t base;
  } pair[] = {{"uaddlp", 0x2E202800}, {"saddlp", 0x0E202800}, {"uadalp", 0x2E206800}, {"sadalp", 0x0E206800}};
  if (mn[1] == 'a')
    for (size_t i = 0; i < sizeof(pair) / sizeof(*pair); i++) {
      if (strcmp(mn, pair[i].name))
        continue;
      if (n != 2 || !VEC0())
        asm_error("'%s' needs 2 vector operands", mn);
      Reg rn = need_vec(ops[1]);
      uint32_t sz = vec_size(&rn), q = vec_q(&rn);
      if (sz == 3 || vec_size(&r0) != sz + 1 || (sz < 2 && vec_q(&r0) != q))
        asm_error("bad arrangement for '%s'", mn);
      emit32(pair[i].base | (q << 30) | (sz << 22) | (rn.num << 5) | r0.num);
      return true;
    }

  // add・sub（ベクトル）
  if (n == 3 && (MN_IS("add") || MN_IS("sub")) && VEC0()) {
    enc_v3same(MN_IS("add") ? 0x0E208400 : 0x2E208400, true, ops, n);
    return true;
  }
  for (size_t i = 0; i < sizeof(same) / sizeof(*same); i++) {
    if (mn[0] != same[i].name[0] || strcmp(mn, same[i].name))
      continue;
    // cmeq Vd, Vn, #0（two-register misc）
    if (n == 3 && is_zero_operand(ops[2])) {
      uint32_t base = MN_IS("cmeq") ? 0x0E209800 : MN_IS("cmgt") ? 0x0E208800
                    : MN_IS("cmge") ? 0x2E208800 : 0;
      if (!base)
        asm_error("'%s' with zero is not supported", mn);
      Reg rd = need_vec(ops[0]), rn = need_vec(ops[1]);
      emit32(base | (vec_q(&rd) << 30) | (vec_size(&rd) << 22) | (rn.num << 5) | rd.num);
      return true;
    }
    enc_v3same(same[i].base, same[i].has_size, ops, n);
    return true;
  }

  // shrn・shrn2・rshrn・rshrn2 Vd.Ta, Vn.Tb, #shift
  if (MN_IS("shrn") || MN_IS("shrn2") || MN_IS("rshrn") ||
      MN_IS("rshrn2")) {
    if (n != 3)
      asm_error("expected 3 operands");
    Reg rd = need_vec(ops[0]), rn = need_vec(ops[1]);
    int64_t sh = parse_imm(ops[2]);
    int esize = 8 << vec_size(&rd);
    if (sh < 1 || sh > esize)
      asm_error("shift amount out of range");
    uint32_t immhb = 2 * esize - sh;
    uint32_t base = mn[0] == 'r' ? 0x0F008C00 : 0x0F008400;
    emit32(base | (vec_q(&rd) << 30) | (immhb << 16) | (rn.num << 5) | rd.num);
    return true;
  }

  // dup Vd.T, Rn ／ dup Vd.T, Vn.Ts[i]
  if (MN_IS("dup") && n == 2 && VEC0()) {
    Reg rn;
    if (!parse_reg(ops[1], &rn))
      asm_error("bad operand: '%s'", ops[1]);
    uint32_t size = vec_size(&r0);
    if (rn.kind == RK_VE) {
      emit32(0x0E000400 | (vec_q(&r0) << 30) | (elem_imm5(&rn) << 16) | (rn.num << 5) | r0.num);
      return true;
    }
    if (rn.kind != RK_X && rn.kind != RK_W)
      asm_error("bad operand: '%s'", ops[1]);
    emit32(0x0E000C00 | (vec_q(&r0) << 30) | ((1u << size) << 16) | (rn.num << 5) | r0.num);
    return true;
  }

  if ((!strncmp(mn, "ld", 2) || !strncmp(mn, "st", 2)) && mn[2] >= '1' && mn[2] <= '4' && !mn[3]) {
    enc_ldst1(mn[0] == 'l', mn[2] - '0', ops, n);
    return true;
  }
#undef VEC0
  return false;
}
