// 内蔵アセンブラ（AArch64）: フィックスアップ（分岐先・番地を埋めるか、リロケーションにする）

#include "asm_a64.h"

static void patch32(AsmSection *sec, int64_t ofs, uint32_t bits) {
  uint32_t w;
  memcpy(&w, sec->data + ofs, 4);
  w |= bits;
  memcpy(sec->data + ofs, &w, 4);
}

//
// フィックスアップ（アセンブルの最後に、解決するかリロケーションにする）
//

TLS Fixup *asm_fixups;
TLS int32_t asm_nfix, asm_capfix;

void asm_add_fixup(FixKind kind, int rtype, bool adjustable, const char *sym, int64_t addend) {
  if (asm_nfix == asm_capfix)
    GrowArr(asm_fixups, &asm_capfix);
  asm_fixups[asm_nfix++] = (Fixup){
    .sec = asm_cur_sect, .ofs = asm_cur_sect->size, .kind = kind, .rtype = rtype,
    .adjustable = adjustable, .sym = tmp_strdup(sym), .addend = addend, .line = asm_src_line,
  };
  AsmSymbol *s = asm_get_symbol(sym);
  asm_fixups[asm_nfix - 1].symp = s;
  s->referenced = true;
  // TLS のリロケーション（R_AARCH64_TLS*。512〜573）で参照したシンボルは STT_TLS（GNU as と同じ。
  // 未定義の外部の TLS 変数も TLS になり、リンカが TLS の参照と確かめられる）
  if (rtype >= 512 && rtype <= 573 && s->type == ASM_STT_NOTYPE)
    s->type = ASM_STT_TLS;
}

static void add_reloc(AsmSection *sec, int64_t ofs, int type, const char *sym, bool is_section,
                      int64_t addend) {
  if (sec->nrel == sec->caprel)
    GrowArr(sec->rels, &sec->caprel);
  sec->rels[sec->nrel++] =
    (AsmReloc){.offset = ofs, .type = type, .sym = sym, .is_section = is_section, .addend = addend};
}

static bool is_local_defined(AsmSymbol *s) {
  return s->defined && !s->is_common && s->bind == ASM_STB_LOCAL;
}

void asm_resolve_fixups(void) {
  asm_out->named_marked = true;
  for (int i = 0; i < asm_nfix; i++) {
    Fixup *f = &asm_fixups[i];
    asm_src_line = f->line;
    AsmSymbol *s = resolve_symbol(f->symp ? f->symp : asm_get_symbol(f->sym));
    if (f->kind == FX_DIFF32) {
      AsmSymbol *b = resolve_symbol(asm_get_symbol(f->sub));
      if (!s->defined || !b->defined || s->sect != b->sect)
        asm_error("cannot subtract symbols in different sections");
      int64_t d = s->value + f->addend - b->value;
      if (d < INT32_MIN || d > UINT32_MAX)
        asm_error("value out of range");
      patch32(f->sec, f->ofs, (uint32_t)d);
      continue;
    }
    bool pcrel_branch = f->kind == FX_B26 || f->kind == FX_CALL26 || f->kind == FX_COND19 ||
                        f->kind == FX_TST14 || f->kind == FX_ADR21 || f->kind == FX_LD19;

    if (pcrel_branch && is_local_defined(s) && s->sect == f->sec) {
      int64_t d = s->value + f->addend - f->ofs;
      switch (f->kind) {
      case FX_B26:
      case FX_CALL26:
        if (d & 3 || d < -(1 << 27) || d >= (1 << 27))
          asm_error("branch out of range");
        patch32(f->sec, f->ofs, (d >> 2) & 0x3FFFFFF);
        break;
      case FX_COND19:
      case FX_LD19:
        if (d & 3 || d < -(1 << 20) || d >= (1 << 20))
          asm_error(f->kind == FX_LD19 ? "literal out of range" : "conditional branch out of range");
        patch32(f->sec, f->ofs, ((d >> 2) & 0x7FFFF) << 5);
        break;
      case FX_TST14:
        if (d & 3 || d < -(1 << 15) || d >= (1 << 15))
          asm_error("test-and-branch out of range");
        patch32(f->sec, f->ofs, ((d >> 2) & 0x3FFF) << 5);
        break;
      case FX_ADR21:
        if (d < -(1 << 20) || d >= (1 << 20))
          asm_error("adr out of range");
        patch32(f->sec, f->ofs, ((d & 3) << 29) | (((d >> 2) & 0x7FFFF) << 5));
        break;
      default:
        internal_error();
      }
      continue;
    }

    int type;
    switch (f->kind) {
    case FX_ABS64:  type = R_ABS64; break;
    case FX_ABS32:  type = R_ABS32; break;
    case FX_ABS16:  type = R_ABS16; break;
    case FX_PREL32: type = R_PREL32; break;
    case FX_PREL64: type = R_PREL64; break;
    case FX_B26:    type = R_JUMP26; break;
    case FX_CALL26: type = R_CALL26; break;
    case FX_COND19: type = R_CONDBR19; break;
    case FX_TST14:  type = R_TSTBR14; break;
    case FX_LD19:   type = R_LD_PREL_LO19; break;
    case FX_ADR21:  type = R_ADR_PREL_LO21; break;
    case FX_ADRP:   type = R_ADR_PREL_PG_HI21; break;
    default:        type = f->rtype; break;
    }
    bool adjustable = f->kind != FX_OTHER || f->adjustable;
    if (adjustable && is_local_defined(s)) {
      add_reloc(f->sec, f->ofs, type, s->sect->name, true, s->value + f->addend);
    } else {
      add_reloc(f->sec, f->ofs, type, s->name, false, f->addend);
      s->rel_named = true;
    }
  }
}
