// 内蔵アセンブラ: ロード・ストア、リテラルプール、分岐

#include "../asm_int.h"

//
// ロード・ストア
//

LdSt ldst_info(const char *mn, Reg *rt, bool is_load) {
  LdSt l = {0};
  if (MN_IS("b") || MN_IS("sb") || MN_IS("h") || MN_IS("sh") ||
      MN_IS("sw")) {
    if (!is_gpr(rt))
      asm_error("expected a general register");
    bool sign = mn[0] == 's';
    char w = sign ? mn[1] : mn[0];
    l.size = w == 'b' ? 0 : w == 'h' ? 1 : 2;
    l.scale = 1 << l.size;
    if (!sign)
      l.opc = is_load ? 1 : 0;
    else
      l.opc = is64(rt) ? 2 : 3;
    if (sign && w == 'w' && !is64(rt))
      asm_error("ldrsw needs a 64-bit register");
    if (sign && !is_load)
      asm_error("bad store");
    return l;
  }
  switch (rt->kind) {
  case RK_X: l.size = 3, l.opc = is_load; break;
  case RK_W: l.size = 2, l.opc = is_load; break;
  case RK_B: l.size = 0, l.v = 1, l.opc = is_load; break;
  case RK_H: l.size = 1, l.v = 1, l.opc = is_load; break;
  case RK_S: l.size = 2, l.v = 1, l.opc = is_load; break;
  case RK_D: l.size = 3, l.v = 1, l.opc = is_load; break;
  case RK_Q: l.size = 0, l.v = 1, l.opc = 2 + is_load, l.scale = 16; return l;
  default:   asm_error("bad register for load/store");
  }
  l.scale = 1 << l.size;
  return l;
}

static int lo12_reloc_for(int scale) {
  switch (scale) {
  case 1:  return R_LDST8_ABS_LO12_NC;
  case 2:  return R_LDST16_ABS_LO12_NC;
  case 4:  return R_LDST32_ABS_LO12_NC;
  case 8:  return R_LDST64_ABS_LO12_NC;
  case 16: return R_LDST128_ABS_LO12_NC;
  }
  internal_error();
}

TLS Literal *asm_literals;
TLS int asm_nlit, asm_caplit;
TLS int asm_literal_id;

static const char *literal_label(int size, Expr e) {
  for (int i = 0; i < asm_nlit; i++) {
    Literal *l = &asm_literals[i];
    if (l->sec == asm_cur_sect && l->size == size && l->val == e.val &&
        (l->sym ? e.sym && !strcmp(l->sym, e.sym) : !e.sym))
      return l->label;
  }
  if (asm_nlit == asm_caplit)
    GrowArr(asm_literals, &asm_caplit);
  asm_literals[asm_nlit++] = (Literal){
    .sec = asm_cur_sect, .size = size, .sym = e.sym ? tmp_strdup(e.sym) : NULL, .val = e.val,
    .label = tmp_format(".Lliteral%d", asm_literal_id++),
  };
  return asm_literals[asm_nlit - 1].label;
}

// sec のリテラルを置く（4 バイトのもの、8 バイトのものの順。境界はそれぞれの大きさ）
void asm_flush_literals(AsmSection *sec) {
  AsmSection *save = asm_cur_sect;
  asm_cur_sect = sec;
  for (int size = 4; size <= 8; size *= 2) {
    bool aligned = false;
    for (int i = 0; i < asm_nlit; i++) {
      Literal *l = &asm_literals[i];
      if (l->sec != sec || l->size != size)
        continue;
      if (!aligned) {
        int64_t pad = align_to(sec->size, size) - sec->size;
        sec->align = MAX(sec->align, size);
        emit_zero(pad);
        aligned = true;
      }
      asm_define_label(l->label);
      if (l->sym) {
        asm_add_fixup(size == 8 ? FX_ABS64 : FX_ABS32, 0, true, l->sym, l->val);
        emit_le(0, size);
      } else {
        emit_le(l->val, size);
      }
    }
  }
  int j = 0;
  for (int i = 0; i < asm_nlit; i++)
    if (asm_literals[i].sec != sec)
      asm_literals[j++] = asm_literals[i];
  asm_nlit = j;
  asm_cur_sect = save;
}

void enc_ldst(const char *suffix, bool is_load, bool unscaled, char **ops, int n) {
  if (n < 2)
    asm_error("load/store needs 2 operands");
  Reg rt;
  if (!parse_reg(ops[0], &rt))
    asm_error("bad register: '%s'", ops[0]);
  LdSt l = ldst_info(suffix, &rt, is_load);
  Mem m;
  if (is_load && !suffix[0] && !l.v && *skip_space(ops[1]) == '=') {
    // ldr Rt, =式（リテラルプールに値を置き、そこから読む）
    Expr e = parse_expr_all(skip_space(ops[1]) + 1);
    const char *label = literal_label(is64(&rt) ? 8 : 4, e);
    asm_add_fixup(FX_LD19, 0, true, label, 0);
    emit32((is64(&rt) ? 0x58000000 : 0x18000000) | rt.num);
    return;
  }
  if (!parse_mem(ops[1], &m)) {
    // ldr Rt, label（PC 相対のリテラル）
    if (!is_load || suffix[0] || l.v)
      asm_error("bad memory operand: '%s'", ops[1]);
    Expr e = parse_expr_all(ops[1]);
    if (!e.sym)
      asm_error("bad memory operand: '%s'", ops[1]);
    asm_add_fixup(FX_LD19, 0, true, e.sym, e.val);
    emit32((is64(&rt) ? 0x58000000 : 0x18000000) | rt.num);
    return;
  }
  if (n >= 3) {
    if (m.mode != AM_OFFSET || m.imm)
      asm_error("bad post-index addressing");
    m.mode = AM_POST;
    m.imm = parse_imm(ops[2]);
  }
  enc_ldst_mem(&l, unscaled, &rt, &m);
}

// ロード・ストアの本体（オペランドを読んだ後。かけらの記録からも直接呼ぶ）
void enc_ldst_mem(LdSt *lp, bool unscaled, Reg *rtp, Mem *mp) {
  LdSt l = *lp;
  Reg rt = *rtp;
  Mem m = *mp;
  uint32_t common = (l.size << 30) | (l.v << 26) | (l.opc << 22) | (m.base.num << 5) | rt.num;

  switch (m.mode) {
  case AM_OFFSET:
    if (!unscaled && m.imm >= 0 && m.imm % l.scale == 0 && m.imm / l.scale < 4096) {
      emit32(0x39000000 | common | ((uint32_t)(m.imm / l.scale) << 10));
      return;
    }
    if (m.imm < -256 || m.imm > 255)
      asm_error("immediate offset out of range: %" PRIi64, m.imm);
    emit32(0x38000000 | common | (((uint32_t)m.imm & 0x1FF) << 12));
    return;
  case AM_PRE:
  case AM_POST:
    if (m.imm < -256 || m.imm > 255)
      asm_error("immediate offset out of range: %" PRIi64, m.imm);
    emit32(0x38000000 | common | (((uint32_t)m.imm & 0x1FF) << 12) |
           (m.mode == AM_PRE ? 0xC00 : 0x400));
    return;
  case AM_REG: {
    uint32_t option, s = 0;
    switch (m.shift.kind) {
    case SH_NONE: option = 3; break;
    case SH_LSL:  option = 3; break;
    case EX_UXTW: option = 2; break;
    case EX_SXTW: option = 6; break;
    case EX_SXTX: option = 7; break;
    default:      asm_error("bad index extend");
    }
    if ((option == 3 || option == 7) && !is64(&m.index))
      asm_error("index register must be 64-bit");
    if ((option == 2 || option == 6) && is64(&m.index))
      asm_error("index register must be 32-bit");
    if (m.shift.has_amount) {
      int log2 = ctz32(l.scale);
      if (m.shift.amount == log2)
        s = 1;
      else if (m.shift.amount != 0)
        asm_error("bad index shift amount");
      else if (m.shift.kind != SH_LSL)
        s = 0;
    }
    emit32(0x38200800 | common | (m.index.num << 16) | (option << 13) | (s << 12));
    return;
  }
  case AM_RELOC: {
    RelExpr *re = &m.rel;
    int type;
    bool adj = true;
    if (!strcmp(re->mod, "lo12"))
      type = lo12_reloc_for(l.scale);
    else if (!strcmp(re->mod, "got_lo12"))
      type = R_LD64_GOT_LO12_NC, adj = false;
    else if (!strcmp(re->mod, "gottprel_lo12"))
      type = R_TLSIE_LD64_GOTTPREL_LO12_NC, adj = false;
    else if (!strcmp(re->mod, "tlsdesc_lo12"))
      type = R_TLSDESC_LD64_LO12, adj = false;
    else
      asm_error("unsupported relocation for load/store: ':%s:'", re->mod);
    if (!re->e.sym)
      asm_error("relocation needs a symbol");
    if (type != lo12_reloc_for(l.scale) && l.scale != 8)
      asm_error("GOT/TLS relocation needs a 64-bit load");
    asm_add_fixup(FX_OTHER, type, adj, re->e.sym, re->e.val);
    emit32(0x39000000 | common);
    return;
  }
  }
  internal_error();
}

// ldp/stp
void enc_ldstp(bool is_load, bool sw, char **ops, int n) {
  if (n < 3)
    asm_error("ldp/stp needs 3 operands");
  Reg r1, r2;
  if (!parse_reg(ops[0], &r1) || !parse_reg(ops[1], &r2) || r1.kind != r2.kind)
    asm_error("bad register pair");
  Mem m;
  if (!parse_mem(ops[2], &m) || (m.mode != AM_OFFSET && m.mode != AM_PRE))
    asm_error("bad memory operand for ldp/stp");
  uint32_t idx = m.mode == AM_PRE ? 3 : 2;
  if (n >= 4) {
    if (m.mode != AM_OFFSET || m.imm)
      asm_error("bad post-index addressing");
    m.imm = parse_imm(ops[3]);
    idx = 1;
  }
  enc_ldstp_mem(is_load, sw, &r1, &r2, &m, idx);
}

// ldp/stp の本体。idx: 1 = 後置、2 = オフセット、3 = 前置
void enc_ldstp_mem(bool is_load, bool sw, Reg *r1p, Reg *r2p, Mem *mp, uint32_t idx) {
  Reg r1 = *r1p, r2 = *r2p;
  Mem m = *mp;
  uint32_t opc, v = 0;
  int scale;
  switch (r1.kind) {
  case RK_W: opc = 0, scale = 4; break;
  case RK_X: opc = sw ? 1 : 2, scale = sw ? 4 : 8; break;
  case RK_S: opc = 0, v = 1, scale = 4; break;
  case RK_D: opc = 1, v = 1, scale = 8; break;
  case RK_Q: opc = 2, v = 1, scale = 16; break;
  default:   asm_error("bad register for ldp/stp");
  }
  if (m.imm % scale || m.imm / scale < -64 || m.imm / scale > 63)
    asm_error("ldp/stp offset out of range: %" PRIi64, m.imm);
  uint32_t imm7 = (uint32_t)(m.imm / scale) & 0x7F;
  emit32((opc << 30) | 0x28000000 | (v << 26) | (idx << 23) | ((uint32_t)is_load << 22) |
         (imm7 << 15) | (r2.num << 10) | (m.base.num << 5) | r1.num);
}

// 排他・獲得解放のロード・ストア（ldxr、ldaxr、stxr、stlxr、ldar、stlr）
void enc_ldstx(const char *mn, char **ops, int n) {
  // mn は "ldaxrb" などの先頭から、大きさの接尾辞を除いたもの
  size_t len = strlen(mn);
  char last = mn[len - 1];
  int size = -1;
  char base[16];
  snprintf(base, sizeof(base), "%s", mn);
  if (last == 'b' || last == 'h') {
    size = last == 'b' ? 0 : 1;
    base[len - 1] = '\0';
  }
  uint32_t o2, L, o0;
  bool has_status = false;
  if (!strcmp(base, "ldxr"))       o2 = 0, L = 1, o0 = 0;
  else if (!strcmp(base, "ldaxr")) o2 = 0, L = 1, o0 = 1;
  else if (!strcmp(base, "stxr"))  o2 = 0, L = 0, o0 = 0, has_status = true;
  else if (!strcmp(base, "stlxr")) o2 = 0, L = 0, o0 = 1, has_status = true;
  else if (!strcmp(base, "ldar"))  o2 = 1, L = 1, o0 = 1;
  else if (!strcmp(base, "stlr"))  o2 = 1, L = 0, o0 = 1;
  else asm_error("unknown instruction '%s'", mn);

  int i = 0;
  uint32_t rs = 31;
  if (has_status) {
    Reg s = need_gpr(ops[i++]);
    if (is64(&s))
      asm_error("status register must be 32-bit");
    rs = s.num;
  }
  if (i + 2 > n)
    asm_error("missing operands");
  Reg rt = need_gpr(ops[i++]);
  Mem m;
  if (!parse_mem(ops[i], &m) || m.mode != AM_OFFSET || m.imm)
    asm_error("bad memory operand for an exclusive access");
  if (size < 0)
    size = is64(&rt) ? 3 : 2;
  emit32(((uint32_t)size << 30) | 0x08000000 | (o2 << 23) | (L << 22) | (rs << 16) | (o0 << 15) |
         (31 << 10) | (m.base.num << 5) | rt.num);
}

//
// 分岐
//
static Expr need_target(const char *s) {
  Expr e = parse_expr_all(s);
  if (!e.sym)
    asm_error("branch to an absolute address is not supported");
  return e;
}

void enc_branch(FixKind kind, uint32_t opcode, const char *target) {
  Expr e = need_target(target);
  asm_add_fixup(kind, 0, true, e.sym, e.val);
  emit32(opcode);
}
