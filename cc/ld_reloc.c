// リンカ: リロケーション

#include "ld_int.h"

// シンボルのアドレス。未定義の弱いシンボルなら *undef_weak を true にして 0
uint64_t sym_addr(InObj *o, int symidx, bool *undef_weak) {
  *undef_weak = false;
  if (symidx >= o->nsym)
    ld_error("%s: bad symbol index %d", o->name, symidx);
  if (symidx >= o->first_global) {
    LdSym *s = o->gsyms[symidx];
    if (!s->defined) {
      if (s->strong_ref)
        ld_error("undefined reference to '%s'", s->name);
      *undef_weak = true;
    }
    return ldsym_addr(s);
  }
  ElfSym es = get_sym(o, symidx);
  if (es.shndx == SHN_ABS)
    return es.value;
  return section_addr(o, es.shndx) + es.value;
}

static uint64_t page(uint64_t v) {
  return v & ~(uint64_t)0xFFF;
}

static void check_range(InObj *o, const char *what, int64_t v, int64_t lo, int64_t hi) {
  if (v < lo || v > hi)
    ld_error("%s: %s out of range (%lld)", o->name, what, (long long)v);
}

static void patch_insn(uint8_t *p, uint32_t mask, uint32_t bits) {
  uint32_t insn = rd(p, 4);
  wr(p, (insn & ~mask) | (bits & mask), 4);
}

static uint64_t got_addr(int idx) {
  return got_out->addr + 8 * (1 + idx);
}

void relocate_section(InSection *s) {
  InObj *o = s->obj;
  InSection *r = &o->sects[s->rela_idx];
  uint8_t *base = s->out->data + (s->addr - s->out->addr);
  for (uint64_t k = 0; k < r->size / 24; k++) {
    const uint8_t *rp = r->data + k * 24;
    uint64_t off = rd(rp, 8);
    uint64_t info = rd(rp + 8, 8);
    int64_t A = rd(rp + 16, 8);
    int type = info & 0xFFFFFFFF;
    int symidx = info >> 32;
    if (type == R_AARCH64_NONE)
      continue;
    if (off + 4 > s->size && !(type == R_AARCH64_ABS16 || type == R_AARCH64_PREL16))
      ld_error("%s: relocation outside of %s", o->name, s->name);
    bool weak;
    uint64_t S = sym_addr(o, symidx, &weak);
    uint64_t P = s->addr + off;
    uint8_t *loc = base + off;
    int64_t v;

    // 未定義の弱いシンボル（GNU ld と同じ扱い）: bl・b は nop にする。
    // PC 相対のものはシンボルを自分の位置とみなす（オフセットは加数だけ）。絶対値は 0
    if (weak) {
      switch (type) {
      case R_AARCH64_CALL26:
      case R_AARCH64_JUMP26:
        wr(loc, 0xD503201F, 4);
        continue;
      case R_AARCH64_PREL64:
      case R_AARCH64_PREL32:
      case R_AARCH64_PREL16:
      case R_AARCH64_CONDBR19:
      case R_AARCH64_LD_PREL_LO19:
      case R_AARCH64_TSTBR14:
      case R_AARCH64_ADR_PREL_LO21:
      case R_AARCH64_ADR_PREL_PG_HI21:
        S = P;
        break;
      }
    }

    switch (type) {
    case R_AARCH64_ABS64:
      wr(loc, S + A, 8);
      break;
    case R_AARCH64_ABS32:
      v = S + A;
      check_range(o, "R_AARCH64_ABS32", v, INT32_MIN, UINT32_MAX);
      wr(loc, v, 4);
      break;
    case R_AARCH64_ABS16:
      v = S + A;
      check_range(o, "R_AARCH64_ABS16", v, INT16_MIN, UINT16_MAX);
      wr(loc, v, 2);
      break;
    case R_AARCH64_PREL64:
      wr(loc, S + A - P, 8);
      break;
    case R_AARCH64_PREL32:
      v = S + A - P;
      check_range(o, "R_AARCH64_PREL32", v, INT32_MIN, UINT32_MAX);
      wr(loc, v, 4);
      break;
    case R_AARCH64_PREL16:
      v = S + A - P;
      check_range(o, "R_AARCH64_PREL16", v, INT16_MIN, UINT16_MAX);
      wr(loc, v, 2);
      break;
    case R_AARCH64_CALL26:
    case R_AARCH64_JUMP26:
      v = S + A - P;
      if (v & 3)
        ld_error("%s: misaligned branch target", o->name);
      check_range(o, "branch", v, -(1LL << 27), (1LL << 27) - 1);
      patch_insn(loc, 0x03FFFFFF, v >> 2);
      break;
    case R_AARCH64_CONDBR19:
    case R_AARCH64_LD_PREL_LO19:
      v = S + A - P;
      if (v & 3)
        ld_error("%s: misaligned target", o->name);
      check_range(o, "19-bit offset", v, -(1LL << 20), (1LL << 20) - 1);
      patch_insn(loc, 0x7FFFF << 5, (uint32_t)(v >> 2) << 5);
      break;
    case R_AARCH64_TSTBR14:
      v = S + A - P;
      if (v & 3)
        ld_error("%s: misaligned branch target", o->name);
      check_range(o, "test-and-branch", v, -(1LL << 15), (1LL << 15) - 1);
      patch_insn(loc, 0x3FFF << 5, (uint32_t)(v >> 2) << 5);
      break;
    case R_AARCH64_ADR_PREL_LO21:
      v = S + A - P;
      check_range(o, "adr", v, -(1LL << 20), (1LL << 20) - 1);
      patch_insn(loc, (3u << 29) | (0x7FFFF << 5), ((v & 3) << 29) | (((v >> 2) & 0x7FFFF) << 5));
      break;
    case R_AARCH64_ADR_PREL_PG_HI21:
    case R_AARCH64_ADR_GOT_PAGE:
      if (type == R_AARCH64_ADR_GOT_PAGE)
        S = got_addr(*got_slot(o, symidx)), A = 0;
      v = (int64_t)(page(S + A) - page(P)) >> 12;
      check_range(o, "adrp", v, -(1LL << 20), (1LL << 20) - 1);
      patch_insn(loc, (3u << 29) | (0x7FFFF << 5), ((v & 3) << 29) | (((v >> 2) & 0x7FFFF) << 5));
      break;
    case R_AARCH64_ADD_ABS_LO12_NC:
      patch_insn(loc, 0xFFF << 10, ((S + A) & 0xFFF) << 10);
      break;
    case R_AARCH64_LDST8_ABS_LO12_NC:
    case R_AARCH64_LDST16_ABS_LO12_NC:
    case R_AARCH64_LDST32_ABS_LO12_NC:
    case R_AARCH64_LDST64_ABS_LO12_NC:
    case R_AARCH64_LDST128_ABS_LO12_NC:
    case R_AARCH64_LD64_GOT_LO12_NC: {
      int scale = type == R_AARCH64_LDST8_ABS_LO12_NC    ? 0
                : type == R_AARCH64_LDST16_ABS_LO12_NC   ? 1
                : type == R_AARCH64_LDST32_ABS_LO12_NC   ? 2
                : type == R_AARCH64_LDST128_ABS_LO12_NC  ? 4
                                                         : 3;
      if (type == R_AARCH64_LD64_GOT_LO12_NC)
        S = got_addr(*got_slot(o, symidx)), A = 0;
      uint64_t lo = (S + A) & 0xFFF;
      if (lo & ((1 << scale) - 1))
        ld_error("%s: misaligned low 12 bits for a scaled load/store", o->name);
      patch_insn(loc, 0xFFF << 10, (lo >> scale) << 10);
      break;
    }
    // TLS（local-exec）。値は TP からのオフセット
    case R_AARCH64_TLSLE_ADD_TPREL_HI12:
      v = S + A - tls_start + tls_tcb;
      check_range(o, "TLS offset", v, 0, (1LL << 24) - 1);
      patch_insn(loc, 0xFFF << 10, ((v >> 12) & 0xFFF) << 10);
      break;
    case R_AARCH64_TLSLE_ADD_TPREL_LO12:
    case R_AARCH64_TLSLE_ADD_TPREL_LO12_NC:
      v = S + A - tls_start + tls_tcb;
      if (type == R_AARCH64_TLSLE_ADD_TPREL_LO12)
        check_range(o, "TLS offset", v, 0, 0xFFF);
      patch_insn(loc, 0xFFF << 10, (v & 0xFFF) << 10);
      break;
    case R_AARCH64_TLSLE_LDST8_TPREL_LO12_NC:
    case R_AARCH64_TLSLE_LDST16_TPREL_LO12_NC:
    case R_AARCH64_TLSLE_LDST32_TPREL_LO12_NC:
    case R_AARCH64_TLSLE_LDST64_TPREL_LO12_NC:
    case R_AARCH64_TLSLE_LDST128_TPREL_LO12_NC: {
      int scale = type == R_AARCH64_TLSLE_LDST8_TPREL_LO12_NC    ? 0
                : type == R_AARCH64_TLSLE_LDST16_TPREL_LO12_NC   ? 1
                : type == R_AARCH64_TLSLE_LDST32_TPREL_LO12_NC   ? 2
                : type == R_AARCH64_TLSLE_LDST128_TPREL_LO12_NC  ? 4
                                                                 : 3;
      uint64_t lo = (S + A - tls_start + tls_tcb) & 0xFFF;
      if (lo & ((1 << scale) - 1))
        ld_error("%s: misaligned low 12 bits for a scaled TLS load/store", o->name);
      patch_insn(loc, 0xFFF << 10, (lo >> scale) << 10);
      break;
    }
    // TLS（initial-exec）。静的リンクなので GNU ld と同じく local-exec に書き換える:
    //   adrp xd, :gottprel:sym          → movz xd, #:tprel_g1:sym, lsl #16
    //   ldr  xd, [xn, :gottprel_lo12:sym] → movk xd, #:tprel_g0_nc:sym
    case R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21:
    case R_AARCH64_TLSIE_LD64_GOTTPREL_LO12_NC: {
      v = S + A - tls_start + tls_tcb;
      check_range(o, "TLS offset", v, 0, UINT32_MAX);
      uint32_t reg = rd(loc, 4) & 0x1F;
      if (type == R_AARCH64_TLSIE_ADR_GOTTPREL_PAGE21)
        wr(loc, 0xD2A00000 | (((v >> 16) & 0xFFFF) << 5) | reg, 4);
      else
        wr(loc, 0xF2800000 | ((v & 0xFFFF) << 5) | reg, 4);
      break;
    }
    default:
      ld_error("%s: unsupported relocation type %d in %s", o->name, type, s->name);
    }
  }
}
