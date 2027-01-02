// 内蔵アセンブラ: 中間表現の記録（かけら。ir_rec.c）を、文字列を経ずに読む

#include "../asm_int.h"

// 型付きの記録のオペランドを Reg に（parse_reg と同じ結果）。レジスタでなければ false
static bool ao_reg(const AOp *o, Reg *r) {
  if (o->kind != AO_REG)
    return false;
  *r = (Reg){0};
  switch (o->c) {
  case 'x': r->kind = o->r == 32 ? RK_SP : RK_X; break;
  case 'w': r->kind = o->r == 32 ? RK_WSP : RK_W; break;
  case 's': r->kind = RK_S; break;
  case 'd': r->kind = RK_D; break;
  case 'q': r->kind = RK_Q; break;
  default:  return false;
  }
  r->num = o->r == 32 ? 31 : o->r;
  return true;
}

// AO_MEM を Mem に（parse_mem と同じ結果。後置は AM_POST まで決める）
static bool ao_mem(const AOp *o, Mem *m) {
  if (o->kind != AO_MEM)
    return false;
  *m = (Mem){.mode = AM_OFFSET};
  m->base = (Reg){.kind = o->r == 32 ? RK_SP : RK_X, .num = o->r == 32 ? 31 : o->r};
  switch (o->mode) {
  case AOM_OFF:
  case AOM_OFF0: m->imm = o->imm; return true;
  case AOM_PRE:  m->mode = AM_PRE, m->imm = o->imm; return true;
  case AOM_POST: m->mode = AM_POST, m->imm = o->imm; return true;
  case AOM_IDX:
  case AOM_IDXLSL:
    m->mode = AM_REG;
    m->index = (Reg){.kind = RK_X, .num = o->idx};
    m->shift = (Shift){.kind = SH_NONE};
    if (o->mode == AOM_IDXLSL)
      m->shift = (Shift){.kind = SH_LSL, .amount = o->sh, .has_amount = true};
    return true;
  case AOM_IDXSX:
    m->mode = AM_REG;
    m->index = (Reg){.kind = RK_W, .num = o->idx};
    m->shift = (Shift){.kind = EX_SXTW, .amount = o->sh, .has_amount = o->sh != 0};
    return true;
  case AOM_LO12:
    m->mode = AM_RELOC;
    strcpy(m->rel.mod, "lo12");
    m->rel.e = (Expr){.sym = (char *)o->s, .val = o->imm};
    return true;
  case AOM_GOTLO:
    m->mode = AM_RELOC;
    strcpy(m->rel.mod, "got_lo12");
    m->rel.e = (Expr){.sym = (char *)o->s};
    return true;
  }
  return false;
}

// 分岐の行き先（ラベル・シンボル）
static const char *ao_target(const AOp *o) {
  return o->kind == AO_TEXT || (o->kind == AO_SYM && o->mode == AS_PLAIN) ? o->s : NULL;
}

// オペランドが sp を使えないレジスタ（x・w）
static bool ao_gpr(const AOp *o, Reg *r) {
  return ao_reg(o, r) && is_gpr(r);
}

static bool is_sp(const Reg *r) {
  return r->kind == RK_SP || r->kind == RK_WSP;
}

// ずらし方の番号（lsl 0、lsr 1、asr 2、ror 3）。ずらすオペランドでないか、レジスタの幅を超えていれば -1
static int ao_shift(const AOp *o, const Reg *rd) {
  static const char *const names[] = {"lsl", "lsr", "asr", "ror"};
  if (o->kind != AO_SHIFT || o->sh >= reg_width(rd))
    return -1;
  for (int i = 0; i < 4; i++)
    if (!strcmp(o->s, names[i]))
      return i;
  return -1;
}

static bool frag_mov(const AOp *op, int n) {
  Reg rd, rn;
  if (n != 2 || !ao_reg(&op[0], &rd) || !is_gpr_or_sp(&rd))
    return false;
  if (op[1].kind == AO_IMM) {
    enc_mov_imm(&rd, op[1].imm);
    return true;
  }
  if (!ao_reg(&op[1], &rn) || !is_gpr_or_sp(&rn))
    return false;
  if (is_sp(&rd) || is_sp(&rn))
    emit32(sf_bit(&rd) | 0x11000000 | (rn.num << 5) | rd.num);
  else
    emit32(sf_bit(&rd) | 0x2A000000 | (rn.num << 16) | (31 << 5) | rd.num);
  return true;
}

// movz・movk・movn
static bool frag_movwide(const char *mn, const AOp *op, int n) {
  Reg rd;
  if ((n != 2 && n != 3) || !ao_gpr(&op[0], &rd) || op[1].kind != AO_IMM)
    return false;
  int hw = 0;
  if (n == 3) {
    if (op[2].kind != AO_SHIFT || strcmp(op[2].s, "lsl") || op[2].sh % 16)
      return false;
    hw = op[2].sh / 16;
  }
  int64_t imm = op[1].imm;
  if (imm < 0 || imm > 0xFFFF || hw > (is64(&rd) ? 3 : 1))
    return false;
  int opc = mn[3] == 'z' ? 2 : mn[3] == 'k' ? 3 : 0;
  emit32(sf_bit(&rd) | (opc << 29) | 0x12800000 | (hw << 21) | ((uint32_t)imm << 5) | rd.num);
  return true;
}

// ldr・str の仲間と ldp・stp
static bool frag_ldst(const char *mn, const AOp *op, int n) {
  Reg rt, rt2;
  Mem m;
  if (n == 2 && ao_reg(&op[0], &rt) && ao_mem(&op[1], &m)) {
    const LdStName *f = find_ldst(mn);
    if (!f)
      return false;
    LdSt l = ldst_info(f->suffix, &rt, f->load);
    enc_ldst_mem(&l, f->unscaled, &rt, &m);
    return true;
  }
  if ((MN_IS("ldp") || MN_IS("stp")) && n == 3 && ao_reg(&op[0], &rt) && ao_reg(&op[1], &rt2) &&
      rt.kind == rt2.kind && ao_mem(&op[2], &m) && m.mode != AM_REG && m.mode != AM_RELOC) {
    uint32_t idx = m.mode == AM_PRE ? 3 : m.mode == AM_POST ? 1 : 2;
    enc_ldstp_mem(mn[0] == 'l', false, &rt, &rt2, &m, idx);
    return true;
  }
  return false;
}

static bool frag_adrp(const AOp *op, int n) {
  Reg rd;
  if (n != 2 || !ao_gpr(&op[0], &rd) || op[1].kind != AO_SYM)
    return false;
  if (op[1].mode == AS_PLAIN)
    asm_add_fixup(FX_ADRP, 0, true, op[1].s, op[1].imm);
  else if (op[1].mode == AS_GOT)
    asm_add_fixup(FX_OTHER, R_ADR_GOT_PAGE, false, op[1].s, 0);
  else
    return false;
  emit32(0x90000000 | rd.num);
  return true;
}

// 条件の選択と ccmp（2026-11-27）。最後のオペランドは AO_COND（値は ir_int.h の cc_name の番号）
static bool frag_cond(const char *mn, const AOp *op, int n) {
  static const uint8_t code[15] = {0, 1, 11, 13, 12, 10, 3, 9, 8, 2, 4, 9, 12, 10, 5};   // 命令の条件の番号
  if (op[n - 1].imm < 0 || op[n - 1].imm >= 15)
    return false;
  uint32_t cond = code[op[n - 1].imm];
  Reg rd, rn, rm;
  if ((MN_IS("cset") || MN_IS("csetm")) && n == 2 && ao_gpr(&op[0], &rd)) {
    Reg zr = {.kind = rd.kind, .num = 31};
    emit_condsel(mn[4] == 'm', mn[4] != 'm', &rd, &zr, &zr, cond ^ 1);
    return true;
  }
  if (MN_IS("csel") && n == 4 && ao_gpr(&op[0], &rd) && ao_gpr(&op[1], &rn) && ao_gpr(&op[2], &rm)) {
    emit_condsel(0, 0, &rd, &rn, &rm, cond);
    return true;
  }
  if (MN_IS("ccmp") && n == 4 && ao_gpr(&op[0], &rn) && op[2].kind == AO_IMM && op[2].imm >= 0 && op[2].imm < 16) {
    uint32_t insn = sf_bit(&rn) | 0x7A400000;
    if (op[1].kind == AO_IMM && op[1].imm >= 0 && op[1].imm < 32)
      insn |= 0x800 | (uint32_t)op[1].imm << 16;
    else if (ao_gpr(&op[1], &rm) && is64(&rm) == is64(&rn))
      insn |= rm.num << 16;
    else
      return false;
    emit32(insn | (cond << 12) | (rn.num << 5) | (uint32_t)op[2].imm);
    return true;
  }
  return false;
}

// cmp・cmn（結果を捨てる subs・adds）
static bool frag_cmp(const char *mn, const AOp *op, int n) {
  Reg rn, rm;
  if (n != 2 || !ao_reg(&op[0], &rn) || !is_gpr_or_sp(&rn))
    return false;
  Reg rd = {.kind = is64(&rn) || rn.kind == RK_SP ? RK_X : RK_W, .num = 31};
  bool sub = mn[2] == 'p';
  uint32_t base = sf_bit(&rd) | (sub << 30) | (1u << 29) | (rn.num << 5) | rd.num;
  if (op[1].kind == AO_IMM) {
    check_imm_zr(NULL, &rn, true);
    enc_addsub_immv(base | 0x11000000, sub, op[1].imm, 0);
    return true;
  }
  if (!ao_gpr(&op[1], &rm) || is_sp(&rn))
    return false;
  emit32(base | 0x0B000000 | (rm.num << 16));
  return true;
}

// cbz・cbnz
static bool frag_cbz(const char *mn, const AOp *op, int n) {
  Reg rt;
  if (n != 2 || !ao_gpr(&op[0], &rt) || !ao_target(&op[1]))
    return false;
  asm_add_fixup(FX_COND19, 0, true, ao_target(&op[1]), 0);
  emit32(sf_bit(&rt) | (mn[2] == 'n' ? 0x35000000 : 0x34000000) | rt.num);
  return true;
}

// tbz・tbnz（2026-11-27）
static bool frag_tbz(const char *mn, const AOp *op, int n) {
  Reg rt;
  if (n != 3 || !ao_gpr(&op[0], &rt) || op[1].kind != AO_IMM || op[1].imm < 0 || op[1].imm >= reg_width(&rt) ||
      !ao_target(&op[2]))
    return false;
  asm_add_fixup(FX_TST14, 0, true, ao_target(&op[2]), 0);
  emit32(((uint32_t)(op[1].imm >> 5) << 31) | (mn[2] == 'n' ? 0x37000000 : 0x36000000) |
         ((uint32_t)(op[1].imm & 31) << 19) | rt.num);
  return true;
}

// b・bl・b.条件
static bool frag_branch(const char *mn, const AOp *op, int n) {
  const char *target = n == 1 ? ao_target(&op[0]) : NULL;
  if (!target)
    return false;
  if (MN_IS("bl")) {
    asm_add_fixup(FX_CALL26, 0, true, target, 0);
    emit32(0x94000000);
    return true;
  }
  if (MN_IS("b")) {
    asm_add_fixup(FX_B26, 0, true, target, 0);
    emit32(0x14000000);
    return true;
  }
  int c = mn[1] == '.' ? parse_cond(mn + 2) : -1;
  if (c < 0)
    return false;
  asm_add_fixup(FX_COND19, 0, true, target, 0);
  emit32(0x54000000 | c);
  return true;
}

// and・orr・eor（opc は 0・1・2。2026-12-18）: 論理即値、レジスタ、ずらしたレジスタ。enc_logical2 と同じ
static bool frag_logic(int opc, const AOp *op, int n) {
  Reg rd, rn, rm;
  if ((n != 3 && n != 4) || !ao_gpr(&op[0], &rd) || !ao_gpr(&op[1], &rn))
    return false;
  uint32_t base = sf_bit(&rd) | ((uint32_t)opc << 29) | (rn.num << 5) | rd.num;
  if (op[2].kind == AO_IMM && n == 3) {
    uint32_t bits;
    if (!enc_bitmask((uint64_t)op[2].imm, is64(&rd), &bits))
      return false;     // 文字列の道で誤りにする
    emit32(base | 0x12000000 | bits);
    return true;
  }
  if (!ao_gpr(&op[2], &rm))
    return false;
  int shift = 0, amount = 0;
  if (n == 4) {
    shift = ao_shift(&op[3], &rd);
    amount = op[3].sh;
    if (shift < 0)
      return false;
  }
  emit32(base | 0x0A000000 | ((uint32_t)shift << 22) | (rm.num << 16) | ((uint32_t)amount << 10));
  return true;
}

// sxtb・sxth・sxtw・uxtb・uxth
static bool frag_ext(const char *mn, const AOp *op, int n) {
  Reg rd, rn;
  if (n != 2 || !ao_gpr(&op[0], &rd) || !ao_gpr(&op[1], &rn))
    return false;
  emit_bitfield(mn[0] == 's' ? 0 : 2, &rd, &rn, 0, mn[3] == 'b' ? 7 : mn[3] == 'h' ? 15 : 31);
  return true;
}

// add の 3 つ目が :lo12:・:tprel_…: のとき。base は命令の決まった部分
static bool frag_add_sym(uint32_t base, const AOp *sym, bool lsl12) {
  if (sym->mode == AS_LO12)
    asm_add_fixup(FX_OTHER, R_ADD_ABS_LO12_NC, true, sym->s, 0);
  else if (sym->mode == AS_TPLO)
    asm_add_fixup(FX_OTHER, R_TLSLE_ADD_TPREL_LO12_NC, false, sym->s, 0);
  else if (sym->mode == AS_TPHI)
    asm_add_fixup(FX_OTHER, R_TLSLE_ADD_TPREL_HI12, false, sym->s, 0);
  else
    return false;
  emit32(base | 0x11000000 | ((uint32_t)lsl12 << 22));
  return true;
}

// add・adds・sub・subs
static bool frag_addsub(const char *mn, const AOp *op, int n) {
  Reg rd, rn, rm;
  if ((n != 3 && n != 4) || !ao_reg(&op[0], &rd) || !is_gpr_or_sp(&rd) || !ao_reg(&op[1], &rn) ||
      !is_gpr_or_sp(&rn))
    return false;
  bool sub = mn[0] == 's', setflags = mn[3] == 's';
  bool uses_sp = is_sp(&rd) || is_sp(&rn);
  uint32_t base = sf_bit(&rd) | (sub << 30) | (setflags << 29) | (rn.num << 5) | rd.num;

  if (ao_reg(&op[2], &rm)) {
    if (!is_gpr(&rm))
      return false;
    if (n == 4) {
      // ずらしたレジスタ（lsl・lsr・asr #k。2026-12-18）。この形では番号 31 は xzr（sp は使えない）
      int shift = ao_shift(&op[3], &rd);
      if (uses_sp || shift < 0 || shift > 2)
        return false;
      emit32(base | 0x0B000000 | ((uint32_t)shift << 22) | (rm.num << 16) | ((uint32_t)op[3].sh << 10));
    } else if (uses_sp) {
      emit32(base | 0x0B200000 | (rm.num << 16) | ((is64(&rd) ? 3 : 2) << 13));
    } else {
      emit32(base | 0x0B000000 | (rm.num << 16));
    }
    return true;
  }

  // 即値・シンボル（4 つ目は lsl #0・#12 だけ。enc_addsub_imm と同じ）
  if (n == 4 && (op[3].kind != AO_SHIFT || strcmp(op[3].s, "lsl") || (op[3].sh != 0 && op[3].sh != 12)))
    return false;
  bool lsl12 = n == 4 && op[3].sh == 12;
  if (op[2].kind == AO_IMM) {
    check_imm_zr(&rd, &rn, setflags);
    enc_addsub_immv(base | 0x11000000, sub, op[2].imm, lsl12);
    return true;
  }
  if (op[2].kind != AO_SYM || sub || (op[2].mode == AS_TPHI) != (n == 4))
    return false;
  return frag_add_sym(base, &op[2], lsl12);
}

// よく出る命令を、文字列にせず記録から直接組み立てる（機械語を直接作る形の段階 2。2026-11-16）。
// 結果は文字列から組み立てたときと同じ（cmp_o.sh で .o を比べる）。扱わなければ false（文字列にして読む）
static bool frag_insn(const IrRec *r) {
  const char *mn = r->mn;
  int n = r->nop;
  const AOp *op = r->op;
  switch (mn[0]) {
  case 'a':
    if (MN_IS("add") || MN_IS("adds"))
      return frag_addsub(mn, op, n);
    if (MN_IS("and"))
      return frag_logic(0, op, n);
    return MN_IS("adrp") && frag_adrp(op, n);
  case 'b':
    return frag_branch(mn, op, n);
  case 'c':
    if (n >= 2 && op[n - 1].kind == AO_COND)
      return frag_cond(mn, op, n);
    if (MN_IS("cmp") || MN_IS("cmn"))
      return frag_cmp(mn, op, n);
    return (MN_IS("cbz") || MN_IS("cbnz")) && frag_cbz(mn, op, n);
  case 'e':
    return MN_IS("eor") && frag_logic(2, op, n);
  case 'l':
    return frag_ldst(mn, op, n);
  case 'm':
    if (MN_IS("mov"))
      return frag_mov(op, n);
    return (MN_IS("movz") || MN_IS("movk") || MN_IS("movn")) && frag_movwide(mn, op, n);
  case 'o':
    return MN_IS("orr") && frag_logic(1, op, n);
  case 'r':
    if (!MN_IS("ret") || n != 0)
      return false;
    emit32(0xD65F0000 | (30 << 5));
    return true;
  case 's':
    if (MN_IS("sub") || MN_IS("subs"))
      return frag_addsub(mn, op, n);
    if (MN_IS("sxtb") || MN_IS("sxth") || MN_IS("sxtw"))
      return frag_ext(mn, op, n);
    return frag_ldst(mn, op, n);
  case 't':
    return (MN_IS("tbz") || MN_IS("tbnz")) && frag_tbz(mn, op, n);
  case 'u':
    return (MN_IS("uxtb") || MN_IS("uxth")) && frag_ext(mn, op, n);
  }
  return false;
}

// かけら（.slimcc_frag 番号。cc/ir_*.c の中間表現の関数の記録）を組み立てる（2026-11-16）。型付きの記録は
// オペランドごとに文字列にして assemble_insn に直接渡す（行の切り出し・オペランドの区切りを通らない）。
// 文字列の行（ラベル・アトミックなど）は今までどおり文として読む
// 行の表に足す（opt_line_info のかけら。今のセクションの今の位置から、file の line 行。line 0 は位置がわからない）
void note_line(uint16_t file, uint32_t line) {
  AsmSection *sec = asm_cur_sect;
  if (!sec || (!line && !sec->nline))
    return;
  if (sec->nline) {
    AsmLine *last = &sec->lines[sec->nline - 1];
    if (last->file == file && last->line == line)
      return;
    if (last->offset == (uint32_t)sec->size) {   // 同じ位置: 書き換える
      last->file = file;
      last->line = line;
      return;
    }
  }
  if (sec->nline == sec->capline) {
    sec->capline = sec->capline ? sec->capline * 2 : 256;
    sec->lines = realloc(sec->lines, sizeof(AsmLine) * sec->capline);
  }
  sec->lines[sec->nline++] = (AsmLine){(uint32_t)sec->size, file, line};
}

void assemble_frag(int id) {
  const SlimccFrag *f = slimcc_frag_get(id);
  if (!f)
    asm_error("bad .slimcc_frag %d", id);
  for (int i = 0; i < f->n; i++) {
    const IrRec *r = &f->recs[i];
    note_line(r->file, r->line);
    if (r->kind == IRR_LINE) {
      // ラベルだけの行（.L.ir.1.2: など）は、文として読まずに定義する
      int len = r->len;
      if (len > 1 && r->s[len - 1] == ':' && !in_macro_def() && !Isdigit(r->s[0]) && is_sym_char(r->s[0])) {
        int k = 0;
        while (k < len - 1 && is_sym_char(r->s[k]))
          k++;
        if (k == len - 1) {
          asm_define_label(tmp_strndup(r->s, k));
          continue;
        }
      }
      assemble_chunk(tmp_strndup(r->s, r->len));
      continue;
    }
    if (frag_insn(r))
      continue;
    char buf[1024], mn[16];
    char *ops[4];
    size_t ml = strlen(r->mn);
    memcpy(mn, r->mn, ml + 1);
    int pos = 0;
    for (int k = 0; k < r->nop; k++) {
      ops[k] = buf + pos;
      pos += ao_print(buf + pos, &r->op[k]);
      buf[pos++] = '\0';
    }
    assemble_insn(mn, ops, r->nop);
  }
}
