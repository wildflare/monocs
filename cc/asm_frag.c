// 内蔵アセンブラ: 中間表現の記録（かけら。ir_rec.c）を、文字列を経ずに読む

#include "asm_int.h"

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

// よく出る命令を、文字列にせず記録から直接組み立てる（機械語を直接作る形の段階 2。2026-11-16）。
// 結果は文字列から組み立てたときと同じ（cmp_o.sh で .o を比べる）。扱わなければ false（文字列にして読む）
static bool frag_insn(const IrRec *r) {
  const char *mn = r->mn;
  int n = r->nop;
  const AOp *op = r->op;
  Reg rd, rn, rm;
  Mem m;
  int lopc;
  switch (mn[0]) {
  case 'e':
    if (MN_IS("eor") && (n == 3 || n == 4)) {
      lopc = 2;
      goto logic;
    }
    return false;
  case 'o':
    if (MN_IS("orr") && (n == 3 || n == 4)) {
      lopc = 1;
      goto logic;
    }
    return false;
  case 'm':
    if (MN_IS("mov") && n == 2 && ao_reg(&op[0], &rd) && is_gpr_or_sp(&rd)) {
      if (op[1].kind == AO_IMM) {
        enc_mov_imm(&rd, op[1].imm);
        return true;
      }
      if (!ao_reg(&op[1], &rn) || !is_gpr_or_sp(&rn))
        return false;
      if (rd.kind == RK_SP || rn.kind == RK_SP || rd.kind == RK_WSP || rn.kind == RK_WSP)
        emit32(sf_bit(&rd) | 0x11000000 | (rn.num << 5) | rd.num);
      else
        emit32(sf_bit(&rd) | 0x2A000000 | (rn.num << 16) | (31 << 5) | rd.num);
      return true;
    }
    if ((MN_IS("movz") || MN_IS("movk") || MN_IS("movn")) && (n == 2 || n == 3) &&
        ao_reg(&op[0], &rd) && is_gpr(&rd) && op[1].kind == AO_IMM) {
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
    return false;
  case 'l':
  case 's':
    if (n == 2 && ao_reg(&op[0], &rd) && ao_mem(&op[1], &m)) {
      const LdStName *f = find_ldst(mn);
      if (f) {
        LdSt l = ldst_info(f->suffix, &rd, f->load);
        enc_ldst_mem(&l, f->unscaled, &rd, &m);
        return true;
      }
    }
    if ((MN_IS("ldp") || MN_IS("stp")) && n == 3 && ao_reg(&op[0], &rd) && ao_reg(&op[1], &rn) &&
        rd.kind == rn.kind && ao_mem(&op[2], &m) && m.mode != AM_REG && m.mode != AM_RELOC) {
      uint32_t idx = m.mode == AM_PRE ? 3 : m.mode == AM_POST ? 1 : 2;
      enc_ldstp_mem(mn[0] == 'l', false, &rd, &rn, &m, idx);
      return true;
    }
    if ((MN_IS("sub") || MN_IS("subs")) && (n == 3 || n == 4))
      goto addsub;
    if (MN_IS("sxtb") || MN_IS("sxth") || MN_IS("sxtw"))
      goto ext;
    return false;
  case 'a':
    if ((MN_IS("add") || MN_IS("adds")) && (n == 3 || n == 4))
      goto addsub;
    if (MN_IS("and") && (n == 3 || n == 4)) {
      lopc = 0;
      goto logic;
    }
    if (MN_IS("adrp") && n == 2 && ao_reg(&op[0], &rd) && is_gpr(&rd) && op[1].kind == AO_SYM) {
      if (op[1].mode == AS_PLAIN)
        asm_add_fixup(FX_ADRP, 0, true, op[1].s, 0);
      else if (op[1].mode == AS_GOT)
        asm_add_fixup(FX_OTHER, R_ADR_GOT_PAGE, false, op[1].s, 0);
      else
        return false;
      emit32(0x90000000 | rd.num);
      return true;
    }
    return false;
  case 'c':
    // 条件の選択と ccmp（2026-11-27）。AO_COND の値は ir.inc の cc_name の番号（下の表で命令の条件の番号に）
    if (n >= 2 && op[n - 1].kind == AO_COND && op[n - 1].imm >= 0 && op[n - 1].imm < 15) {
      static const uint8_t code[15] = {0, 1, 11, 13, 12, 10, 3, 9, 8, 2, 4, 9, 12, 10, 5};
      uint32_t cond = code[op[n - 1].imm];
      if ((MN_IS("cset") || MN_IS("csetm")) && n == 2 && ao_reg(&op[0], &rd) && is_gpr(&rd)) {
        Reg zr = {.kind = rd.kind, .num = 31};
        emit_condsel(mn[4] == 'm', mn[4] != 'm', &rd, &zr, &zr, cond ^ 1);
        return true;
      }
      if (MN_IS("csel") && n == 4 && ao_reg(&op[0], &rd) && is_gpr(&rd) && ao_reg(&op[1], &rn) &&
          is_gpr(&rn) && ao_reg(&op[2], &rm) && is_gpr(&rm)) {
        emit_condsel(0, 0, &rd, &rn, &rm, cond);
        return true;
      }
      if (MN_IS("ccmp") && n == 4 && ao_reg(&op[0], &rn) && is_gpr(&rn) && op[2].kind == AO_IMM &&
          op[2].imm >= 0 && op[2].imm < 16) {
        uint32_t insn = (is64(&rn) ? 0x80000000 : 0) | 0x7A400000;
        if (op[1].kind == AO_IMM && op[1].imm >= 0 && op[1].imm < 32)
          insn |= 0x800 | (uint32_t)op[1].imm << 16;
        else if (ao_reg(&op[1], &rm) && is_gpr(&rm) && is64(&rm) == is64(&rn))
          insn |= rm.num << 16;
        else
          return false;
        emit32(insn | (cond << 12) | (rn.num << 5) | (uint32_t)op[2].imm);
        return true;
      }
      return false;
    }
    if ((MN_IS("cmp") || MN_IS("cmn")) && n == 2 && ao_reg(&op[0], &rn) && is_gpr_or_sp(&rn)) {
      rd = (Reg){.kind = is64(&rn) || rn.kind == RK_SP ? RK_X : RK_W, .num = 31};
      bool sub = mn[2] == 'p';
      if (op[1].kind == AO_IMM) {
        check_imm_zr(NULL, &rn, true);
        uint32_t base = sf_bit(&rd) | (sub << 30) | (1u << 29) | 0x11000000 | (rn.num << 5) | rd.num;
        enc_addsub_immv(base, sub, op[1].imm, 0);
        return true;
      }
      if (!ao_reg(&op[1], &rm) || !is_gpr(&rm) || rn.kind == RK_SP || rn.kind == RK_WSP)
        return false;
      emit32(sf_bit(&rd) | (sub << 30) | (1u << 29) | 0x0B000000 | (rm.num << 16) | (rn.num << 5) |
             rd.num);
      return true;
    }
    if ((MN_IS("cbz") || MN_IS("cbnz")) && n == 2 && ao_reg(&op[0], &rd) && is_gpr(&rd) &&
        ao_target(&op[1])) {
      asm_add_fixup(FX_COND19, 0, true, ao_target(&op[1]), 0);
      emit32(sf_bit(&rd) | (mn[2] == 'n' ? 0x35000000 : 0x34000000) | rd.num);
      return true;
    }
    return false;
  case 't':     // tbz・tbnz（2026-11-27）
    if ((MN_IS("tbz") || MN_IS("tbnz")) && n == 3 && ao_reg(&op[0], &rd) && is_gpr(&rd) &&
        op[1].kind == AO_IMM && op[1].imm >= 0 && op[1].imm < reg_width(&rd) && ao_target(&op[2])) {
      asm_add_fixup(FX_TST14, 0, true, ao_target(&op[2]), 0);
      emit32(((uint32_t)(op[1].imm >> 5) << 31) | (mn[2] == 'n' ? 0x37000000 : 0x36000000) |
             ((uint32_t)(op[1].imm & 31) << 19) | rd.num);
      return true;
    }
    return false;
  case 'b':
    if (n != 1 || !ao_target(&op[0]))
      return false;
    if (MN_IS("bl")) {
      asm_add_fixup(FX_CALL26, 0, true, ao_target(&op[0]), 0);
      emit32(0x94000000);
      return true;
    }
    if (MN_IS("b")) {
      asm_add_fixup(FX_B26, 0, true, ao_target(&op[0]), 0);
      emit32(0x14000000);
      return true;
    }
    if (mn[1] == '.') {
      int c = parse_cond(mn + 2);
      if (c < 0)
        return false;
      asm_add_fixup(FX_COND19, 0, true, ao_target(&op[0]), 0);
      emit32(0x54000000 | c);
      return true;
    }
    return false;
  case 'u':
    if (MN_IS("uxtb") || MN_IS("uxth"))
      goto ext;
    return false;
  case 'r':
    if (MN_IS("ret") && n == 0) {
      emit32(0xD65F0000 | (30 << 5));
      return true;
    }
    return false;
  }
  return false;

logic:
  // and・orr・eor（2026-12-18）: 論理即値、レジスタ、ずらしたレジスタ（lsl・lsr・asr・ror #k）。enc_logical2 と同じ
  if (!ao_reg(&op[0], &rd) || !is_gpr(&rd) || !ao_reg(&op[1], &rn) || !is_gpr(&rn))
    return false;
  if (op[2].kind == AO_IMM && n == 3) {
    uint32_t bits;
    if (!enc_bitmask((uint64_t)op[2].imm, is64(&rd), &bits))
      return false;     // 文字列の道で誤りにする
    emit32(sf_bit(&rd) | ((uint32_t)lopc << 29) | 0x12000000 | bits | (rn.num << 5) | rd.num);
    return true;
  }
  if (!ao_reg(&op[2], &rm) || !is_gpr(&rm))
    return false;
  {
    uint32_t shift = 0, amount = 0;
    if (n == 4) {
      if (op[3].kind != AO_SHIFT)
        return false;
      shift = !strcmp(op[3].s, "lsl") ? 0 : !strcmp(op[3].s, "lsr") ? 1 : !strcmp(op[3].s, "asr") ? 2
            : !strcmp(op[3].s, "ror") ? 3 : 4;
      amount = op[3].sh;
      if (shift > 3 || amount >= (is64(&rd) ? 64u : 32u))
        return false;
    }
    emit32(sf_bit(&rd) | ((uint32_t)lopc << 29) | 0x0A000000 | (shift << 22) | (rm.num << 16) | (amount << 10) |
           (rn.num << 5) | rd.num);
    return true;
  }

ext:
  // sxtb・sxth・sxtw・uxtb・uxth
  if (n != 2 || !ao_reg(&op[0], &rd) || !is_gpr(&rd) || !ao_reg(&op[1], &rn) || !is_gpr(&rn))
    return false;
  emit_bitfield(mn[0] == 's' ? 0 : 2, &rd, &rn, 0, mn[3] == 'b' ? 7 : mn[3] == 'h' ? 15 : 31);
  return true;

addsub:
  // add・sub（即値、:lo12:、シフトのないレジスタ）
  if (!ao_reg(&op[0], &rd) || !is_gpr_or_sp(&rd) || !ao_reg(&op[1], &rn) || !is_gpr_or_sp(&rn))
    return false;
  {
    bool sub = mn[0] == 's';
    bool setflags = mn[3] == 's';
    if (n == 4 && ao_reg(&op[2], &rm)) {
      // ずらしたレジスタ（lsl・lsr・asr #k。2026-12-18）。この形では番号 31 は xzr（sp は使えない）
      if (!is_gpr(&rm) || rd.kind == RK_SP || rd.kind == RK_WSP || rn.kind == RK_SP || rn.kind == RK_WSP ||
          op[3].kind != AO_SHIFT)
        return false;
      uint32_t shift = !strcmp(op[3].s, "lsl") ? 0 : !strcmp(op[3].s, "lsr") ? 1 : !strcmp(op[3].s, "asr") ? 2 : 3;
      if (shift > 2 || op[3].sh >= (is64(&rd) ? 64 : 32))
        return false;
      emit32(sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x0B000000 | (shift << 22) | (rm.num << 16) |
             ((uint32_t)op[3].sh << 10) | (rn.num << 5) | rd.num);
      return true;
    }
    if (n == 4) {
      // 即値・:tprel_hi12: の lsl #0・#12 だけ（enc_addsub_imm と同じ）
      if (op[3].kind != AO_SHIFT || strcmp(op[3].s, "lsl") || (op[3].sh != 0 && op[3].sh != 12))
        return false;
      if (op[2].kind == AO_SYM && op[2].mode == AS_TPHI && !sub) {
        asm_add_fixup(FX_OTHER, R_TLSLE_ADD_TPREL_HI12, false, op[2].s, 0);
        emit32(sf_bit(&rd) | (setflags << 29) | 0x11000000 | ((uint32_t)(op[3].sh == 12) << 22) |
               (rn.num << 5) | rd.num);
        return true;
      }
      if (op[2].kind != AO_IMM)
        return false;
      check_imm_zr(&rd, &rn, setflags);
      uint32_t base = sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x11000000 | (rn.num << 5) | rd.num;
      enc_addsub_immv(base, sub, op[2].imm, op[3].sh == 12);
      return true;
    }
    if (op[2].kind == AO_IMM) {
      check_imm_zr(&rd, &rn, setflags);
      uint32_t base = sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x11000000 | (rn.num << 5) | rd.num;
      enc_addsub_immv(base, sub, op[2].imm, 0);
      return true;
    }
    if (op[2].kind == AO_SYM && op[2].mode == AS_TPLO && !sub) {
      asm_add_fixup(FX_OTHER, R_TLSLE_ADD_TPREL_LO12_NC, false, op[2].s, 0);
      emit32(sf_bit(&rd) | (setflags << 29) | 0x11000000 | (rn.num << 5) | rd.num);
      return true;
    }
    if (op[2].kind == AO_SYM && op[2].mode == AS_LO12 && !sub) {
      asm_add_fixup(FX_OTHER, R_ADD_ABS_LO12_NC, true, op[2].s, 0);
      emit32(sf_bit(&rd) | (setflags << 29) | 0x11000000 | (rn.num << 5) | rd.num);
      return true;
    }
    if (!ao_reg(&op[2], &rm) || !is_gpr(&rm))
      return false;
    if (rd.kind == RK_SP || rd.kind == RK_WSP || rn.kind == RK_SP || rn.kind == RK_WSP) {
      uint32_t option = is64(&rd) ? 3 : 2;
      emit32(sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x0B200000 | (rm.num << 16) |
             (option << 13) | (rn.num << 5) | rd.num);
      return true;
    }
    emit32(sf_bit(&rd) | (sub << 30) | (setflags << 29) | 0x0B000000 | (rm.num << 16) |
           (rn.num << 5) | rd.num);
    return true;
  }
}

// かけら（.slimcc_frag 番号。cc/ir.inc の中間表現の関数の記録）を組み立てる（2026-11-16）。型付きの記録は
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
      pos += slimcc_ao_print(buf + pos, &r->op[k]);
      buf[pos++] = '\0';
    }
    assemble_insn(mn, ops, r->nop);
  }
}
