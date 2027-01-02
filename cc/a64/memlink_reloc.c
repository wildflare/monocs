// メモリ上のリンカ: リロケーション

#include "../memlink_int.h"

static uint32_t rd32(uint8_t *p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

static void wr32(uint8_t *p, uint32_t v) {
  memcpy(p, &v, 4);
}

static void wr64(uint8_t *p, uint64_t v) {
  memcpy(p, &v, 8);
}

// 命令の即値の欄を書き換える（mask は欄の位置）
static void patch(uint8_t *p, uint32_t mask, uint32_t bits) {
  wr32(p, (rd32(p) & ~mask) | (bits & mask));
}

static bool fits_signed(int64_t v, int bits) {
  return v >= -(1LL << (bits - 1)) && v < (1LL << (bits - 1));
}

// adr・adrp の 21 ビットの欄
static void patch_adr(uint8_t *p, int64_t d) {
  patch(p, (3u << 29) | (0x7FFFF << 5), ((uint32_t)(d & 3) << 29) | ((uint32_t)((d >> 2) & 0x7FFFF) << 5));
}

// add・ldr などの 12 ビットの欄
static void patch_imm12(uint8_t *p, uint64_t v) {
  patch(p, 0xFFF << 10, (uint32_t)(v & 0xFFF) << 10);
}

// 4KB のページの差
static int64_t page_diff(uint64_t to, const uint8_t *from) {
  return (int64_t)((to & ~0xFFFULL) - ((uint64_t)(uintptr_t)from & ~0xFFFULL)) >> 12;
}

static bool is_tls_reloc(int t) {
  return t == R_TLSLE_ADD_TPREL_HI12 || t == R_TLSLE_ADD_TPREL_LO12_NC ||
         t == R_TLSIE_ADR_GOTTPREL_PAGE21 || t == R_TLSIE_LD64_GOTTPREL_LO12_NC;
}

// r が指す、つないでいるプログラムの中の TLS の変数の、TP からの位置（なければ NULL）
static void *find_tls(MemLink *l, int k, const AsmReloc *r) {
  if (!r->is_section) {
    void *tl = hashmap_get(&l->tls_locals[k], r->sym);
    return tl ? tl : hashmap_get(&l->tls_syms, r->sym);
  }
  void *tl = NULL;
  if (l->tls_base >= 0) {
    AsmObj *obj = l->objs[k];
    for (int m = 0; m < obj->nsect; m++)
      if ((obj->sects[m]->flags & ASM_SHF_TLS) && !strcmp(obj->sects[m]->name, r->sym))
        tl = (void *)(intptr_t)(l->tls_off + l->tls_pos[k][m]);
  }
  return tl;
}

// プログラムの中の TLS の変数（local-exec）: add 2 つに、TP からの位置を入れる
static void reloc_tls_le(MemLink *l, const AsmReloc *r, uint8_t *P, void *tl) {
  if (!tl) {
    link_error(l, "undefined thread-local symbol '%s'", r->sym);
    return;
  }
  uint64_t ofs = (uint64_t)(uintptr_t)tl + r->addend;
  if (ofs >= (1u << 24)) {
    link_error(l, "thread-local offset out of range for '%s'", r->sym);
    return;
  }
  patch_imm12(P, r->type == R_TLSLE_ADD_TPREL_HI12 ? ofs >> 12 : ofs);
}

// 外部の TLS の変数（initial-exec）:
//   adrp xd, :gottprel:sym → movz xd, #(オフセット >> 16), lsl #16
//   ldr xd, [xn, :gottprel_lo12:sym] → movk xd, #(オフセット & 0xFFFF)
static void reloc_tls_ie(MemLink *l, int k, const AsmReloc *r, uint8_t *P, void *tl) {
  void *a = tl;
  if (!a) {
    if (r->is_section || hashmap_get(&l->locals[k], r->sym) || hashmap_get(&l->img->syms, r->sym)) {
      link_error(l, "'%s' is not a thread-local variable", r->sym);
      return;
    }
    char name[256];
    snprintf(name, sizeof(name), "tls:%s", r->sym);
    a = l->resolve ? l->resolve(name, l->ctx) : NULL;
  }
  if (!a) {
    link_error(l, "undefined thread-local symbol '%s'", r->sym);
    return;
  }
  uint64_t ofs = (uint64_t)(uintptr_t)a + r->addend;
  if (ofs > UINT32_MAX) {
    link_error(l, "thread-local offset out of range for '%s'", r->sym);
    return;
  }
  uint32_t reg = rd32(P) & 0x1F;
  if (r->type == R_TLSIE_ADR_GOTTPREL_PAGE21)
    wr32(P, 0xD2A00000 | (uint32_t)((ofs >> 16) & 0xFFFF) << 5 | reg);
  else
    wr32(P, 0xF2800000 | (uint32_t)(ofs & 0xFFFF) << 5 | reg);
}

static bool is_weak_ref(const AsmObj *obj, const char *name) {
  const AsmSymbol *s = NULL;
  for (int i = 0; i < obj->nsym; i++)
    if (!strcmp(obj->syms[i]->name, name))
      s = obj->syms[i];
  return s && s->bind == ASM_STB_WEAK;
}

// r が指すものの番地。見つからなければ誤りにして false（弱い参照なら 0）
static bool find_target(MemLink *l, int k, const AsmReloc *r, uint64_t *addr) {
  void *a;
  if (r->is_section) {
    a = hashmap_get(&l->sect_addr[k], r->sym);
  } else {
    a = hashmap_get(&l->locals[k], r->sym);
    if (!a)
      a = hashmap_get(&l->img->syms, r->sym);
    if (!a && l->resolve)
      a = l->resolve(r->sym, l->ctx);   // 定義されていない（外部の）シンボル
    if (!a && !is_weak_ref(l->objs[k], r->sym)) {
      link_error(l, "undefined symbol '%s'", r->sym);
      return false;
    }
  }
  *addr = (uint64_t)(uintptr_t)a;
  return true;
}

// 番地 X を入れた GOT の項目（同じ宛先には 1 つだけ）。足りなければ誤りにして NULL
static uint8_t *got_entry(MemLink *l, uint64_t X) {
  char key[48];
  snprintf(key, sizeof(key), "%" PRIx64, X);
  uint8_t *G = hashmap_get(&l->got, key);
  if (G)
    return G;
  if (l->ngot_used == l->ngot) {
    link_error(l, "too many GOT entries");
    return NULL;
  }
  G = link_at(l, l->got_base) + (int64_t)l->ngot_used++ * 8;
  wr64(G, X);
  hashmap_put(&l->got, strdup(key), G);
  return G;
}

// X へ飛ぶ中継コード: ldr x16, #8; br x16; .xword X（同じ宛先には 1 つだけ）
static uint8_t *branch_stub(MemLink *l, uint64_t X) {
  char key[48];
  snprintf(key, sizeof(key), "%" PRIx64, X);
  uint8_t *stub = hashmap_get(&l->stubs, key);
  if (stub)
    return stub;
  stub = link_at(l, l->stub_base) + (int64_t)l->nstub++ * STUB_SIZE;
  wr32(stub, 0x58000050);     // ldr x16, #8
  wr32(stub + 4, 0xD61F0200); // br x16
  wr64(stub + 8, X);
  hashmap_put(&l->stubs, strdup(key), stub);
  return stub;
}

// :lo12: のロード・ストアの、大きさの 2 の対数
static int ldst_shift(int type) {
  switch (type) {
  case R_LDST8_ABS_LO12_NC: return 0;
  case R_LDST16_ABS_LO12_NC: return 1;
  case R_LDST32_ABS_LO12_NC: return 2;
  case R_LDST64_ABS_LO12_NC: return 3;
  default: return 4;
  }
}

// P にある欄に、宛先 X（= S + A）を入れる
static void apply_reloc(MemLink *l, const AsmReloc *r, uint8_t *P, uint64_t X) {
  int64_t pcrel = (int64_t)(X - (uint64_t)(uintptr_t)P);
  switch (r->type) {
  case R_ADR_GOT_PAGE:
  case R_LD64_GOT_LO12_NC: {
    uint8_t *G = got_entry(l, X);
    if (!G)
      return;
    if (r->type == R_ADR_GOT_PAGE)
      patch_adr(P, page_diff((uint64_t)(uintptr_t)G, P));
    else
      patch_imm12(P, ((uintptr_t)G & 0xFFF) >> 3);
    return;
  }
  case R_ABS64:
    wr64(P, X);
    return;
  case R_ABS32:
    if ((int64_t)X != (int32_t)X && X != (uint32_t)X)
      link_error(l, "R_AARCH64_ABS32 out of range for '%s'", r->sym);
    wr32(P, (uint32_t)X);
    return;
  case R_ABS16:
    P[0] = X, P[1] = X >> 8;
    return;
  case R_PREL64:
    wr64(P, pcrel);
    return;
  case R_PREL32:
    if (!fits_signed(pcrel, 32))
      link_error(l, "R_AARCH64_PREL32 out of range for '%s'", r->sym);
    wr32(P, (uint32_t)pcrel);
    return;
  case R_CALL26:
  case R_JUMP26:
    if (pcrel & 3 || !fits_signed(pcrel, 28))
      pcrel = branch_stub(l, X) - P;
    patch(P, 0x3FFFFFF, (uint32_t)(pcrel >> 2));
    return;
  case R_CONDBR19:
  case R_LD_PREL_LO19:
    if (pcrel & 3 || !fits_signed(pcrel, 21))
      link_error(l, "branch out of range for '%s'", r->sym);
    patch(P, 0x7FFFF << 5, (uint32_t)(pcrel >> 2) << 5);
    return;
  case R_TSTBR14:
    if (pcrel & 3 || !fits_signed(pcrel, 16))
      link_error(l, "test-and-branch out of range for '%s'", r->sym);
    patch(P, 0x3FFF << 5, (uint32_t)(pcrel >> 2) << 5);
    return;
  case R_ADR_PREL_LO21:
    if (!fits_signed(pcrel, 21))
      link_error(l, "adr out of range for '%s'", r->sym);
    patch_adr(P, pcrel);
    return;
  case R_ADR_PREL_PG_HI21: {
    int64_t d = page_diff(X, P);
    if (!fits_signed(d, 21))
      link_error(l, "adrp out of range for '%s'", r->sym);
    patch_adr(P, d);
    return;
  }
  case R_ADD_ABS_LO12_NC:
    patch_imm12(P, X);
    return;
  case R_LDST8_ABS_LO12_NC:
  case R_LDST16_ABS_LO12_NC:
  case R_LDST32_ABS_LO12_NC:
  case R_LDST64_ABS_LO12_NC:
  case R_LDST128_ABS_LO12_NC: {
    int shift = ldst_shift(r->type);
    if (X & ((1u << shift) - 1))
      link_error(l, "misaligned address for '%s'", r->sym);
    patch_imm12(P, (X & 0xFFF) >> shift);
    return;
  }
  default:
    link_error(l, "unsupported relocation type %d for '%s'", r->type, r->sym);
    return;
  }
}

static void link_reloc(MemLink *l, int k, const AsmReloc *r, uint8_t *P) {
  void *tl = find_tls(l, k, r);
  if (is_tls_reloc(r->type)) {
    if (r->type == R_TLSLE_ADD_TPREL_HI12 || r->type == R_TLSLE_ADD_TPREL_LO12_NC)
      reloc_tls_le(l, r, P, tl);
    else
      reloc_tls_ie(l, k, r, P, tl);
    return;
  }
  if (tl) {
    link_error(l, "bad reference to the thread-local variable '%s'", r->sym);
    return;
  }
  uint64_t S;
  if (find_target(l, k, r, &S))
    apply_reloc(l, r, P, S + r->addend);
}

void link_relocs(MemLink *l) {
  for (int k = 0; k < l->nobj; k++) {
    AsmObj *obj = l->objs[k];
    for (int i = 0; i < obj->nsect; i++) {
      AsmSection *sec = obj->sects[i];
      if (!(sec->flags & ASM_SHF_ALLOC))
        continue;
      if ((sec->flags & ASM_SHF_TLS) && (l->tls_base < 0 || sec->type == ASM_SHT_NOBITS))
        continue;
      uint8_t *base = link_at(l, l->sect_ofs[k][i]);
      for (int j = 0; j < sec->nrel; j++)
        link_reloc(l, k, &sec->rels[j], base + sec->rels[j].offset);
    }
  }
}

// 中継コードの場所を、いちばん多いときの数だけ取り、GOT の項目の数も数える
void place_stubs(MemLink *l) {
  int nbranch = 0;
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++)
      for (int j = 0; j < l->objs[k]->sects[i]->nrel; j++) {
        int t = l->objs[k]->sects[i]->rels[j].type;
        if (t == R_CALL26 || t == R_JUMP26)
          nbranch++;
        if (t == R_ADR_GOT_PAGE)
          l->ngot++;
      }
  l->size = align_to(l->size, 16);
  l->stub_base = l->size;
  l->size += (int64_t)nbranch * STUB_SIZE;
}
