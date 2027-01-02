// リンカ: 配置（os/board/rpi3/linker.ld と同じにする）と GOT

#include "ld_int.h"

//
// 配置（os/board/rpi3/linker.ld と同じにする）
//

#define STACK_SIZE 0x800000
#define TLS_SPACE_SIZE (4 * 0x100000)

static OutSection *new_out(const char *name, uint32_t type) {
  if (nout == (int)(sizeof(outs) / sizeof(*outs)))
    ld_error("too many output sections");
  OutSection *o = ld_calloc(1, sizeof(OutSection));
  o->name = name;
  o->type = type;
  o->align = 1;
  outs[nout++] = o;
  return o;
}

static bool match(const char *name, const char *pat) {
  size_t n = strlen(pat);
  if (n && pat[n - 1] == '*')
    return !strncmp(name, pat, n - 1);
  return !strcmp(name, pat);
}

static bool match_any(const char *name, const char *const *pats) {
  for (; *pats; pats++)
    if (match(name, *pats))
      return true;
  return false;
}

static bool is_discarded(InSection *s) {
  static const char *const pats[] = {".comment", ".note", ".note.*", ".eh_frame", ".eh_frame_hdr",
                                     NULL};
  return !(s->flags & SHF_ALLOC) || match_any(s->name, pats);
}

TLS static uint64_t dot;

// パターンに合う入力セクションを、ファイルの順・ファイルの中のセクションの順に置く
static void place(OutSection *out, const char *const *pats) {
  for (int i = 0; i < nobj; i++) {
    InObj *o = objs[i];
    for (int j = 1; j < o->nsect; j++) {
      InSection *s = &o->sects[j];
      if (s->placed || is_discarded(s) || s->type == SHT_GROUP || !match_any(s->name, pats))
        continue;
      if (s->type != SHT_PROGBITS && s->type != SHT_NOBITS)
        ld_error("%s: unsupported section type %u of %s", o->name, s->type, s->name);
      dot = align_up(dot, s->align);
      s->addr = dot;
      s->out = out;
      s->placed = true;
      out->align = MAX(out->align, s->align);
      dot += s->size;
    }
  }
}

// 出力セクションの先頭の位置を決める（ALIGN(16) と、中身の境界の大きい方）
static uint64_t max_align_of(const char *const *pats) {
  uint64_t a = 1;
  for (int i = 0; i < nobj; i++)
    for (int j = 1; j < objs[i]->nsect; j++) {
      InSection *s = &objs[i]->sects[j];
      if (!s->placed && !is_discarded(s) && s->type != SHT_GROUP && match_any(s->name, pats))
        a = MAX(a, s->align);
    }
  return a;
}

static void begin_out(OutSection *out, uint64_t align_expr, const char *const *pats) {
  dot = align_up(dot, align_expr);
  dot = align_up(dot, max_align_of(pats));
  out->addr = dot;
}

static void end_out(OutSection *out) {
  out->size = dot - out->addr;
}

// スクリプトで定義するシンボル
static void define_abs(const char *name, uint64_t addr) {
  LdSym *s = map_get(&symtab, name);
  if (!s)
    return; // 参照されていなければ作らない（PROVIDE と同じ扱い。GNU ld は常に作るが結果は同じ）
  if (s->defined && !s->weak_def)
    ld_error("'%s' is defined by both the linker and %s", name, s->obj->name);
  s->defined = true;
  s->weak_def = false;
  s->obj = NULL;
  s->shndx = SHN_ABS;
  s->value = addr;
}

TLS GotEntry *gots;
TLS int ngot, capgot;

static void collect_got(void) {
  for (int i = 0; i < nobj; i++) {
    InObj *o = objs[i];
    for (int j = 1; j < o->nsect; j++) {
      InSection *s = &o->sects[j];
      if (!s->placed || !s->rela_idx)
        continue;
      InSection *r = &o->sects[s->rela_idx];
      for (uint64_t k = 0; k < r->size / 24; k++) {
        const uint8_t *p = r->data + k * 24;
        uint64_t info = rd(p + 8, 8);
        int type = info & 0xFFFFFFFF;
        int symidx = info >> 32;
        if (!ld_uses_got(type))
          continue;
        if (rd(p + 16, 8))
          ld_error("%s: GOT relocation with an addend is not supported", o->name);
        int *slot = got_slot(o, symidx);
        if (*slot >= 0)
          continue;
        if (ngot == capgot)
          GROW(gots, capgot);
        *slot = ngot;
        gots[ngot++] = (GotEntry){
          .gsym = symidx >= o->first_global ? o->gsyms[symidx] : NULL, .obj = o, .sym = symidx,
        };
      }
    }
  }
}

TLS OutSection *got_out, *gotplt_out;

// TLS（GNU ld と同じ。AArch64 の TCB は 16 バイトで、TP からのオフセットは
// 「TLS の先頭（.tdata）からの位置 + align_up(16, TLS の境界)」）
TLS uint64_t tls_start, tls_tcb;

void layout(void) {
  static const char *const text_boot[] = {".text.boot", NULL};
  static const char *const text[] = {".text", ".text.*", NULL};
  static const char *const rodata[] = {".rodata", ".rodata.*", NULL};
  static const char *const tdata[] = {".tdata", ".tdata.*", NULL};
  static const char *const tbss[] = {".tbss", ".tbss.*", NULL};
  static const char *const data[] = {".data", ".data.*", NULL};
  static const char *const bss[] = {".bss", ".bss.*", NULL};
  static const char *const none[] = {NULL};

  nout = 0;
  dot = LOAD_ADDR;
  OutSection *o = new_out(".text", SHT_PROGBITS);
  o->addr = dot;
  place(o, text_boot);
  place(o, text);
  end_out(o);

  o = new_out(".rodata", SHT_PROGBITS);
  begin_out(o, 16, rodata);
  place(o, rodata);
  end_out(o);

  // TLS。GNU ld は .tdata の境界を .tbss の境界まで上げる。.tbss はアドレスを使わない
  // （次のセクションは .tbss の先頭から）
  uint64_t tls_align = MAX(16, MAX(max_align_of(tdata), max_align_of(tbss)));
  o = new_out(".tdata", SHT_PROGBITS);
  begin_out(o, tls_align, tdata);
  tls_start = dot;
  define_abs("__tdata_start", dot);
  place(o, tdata);
  define_abs("__tdata_end", dot);
  end_out(o);
  o->align = MAX(o->align, tls_align);
  o = new_out(".tbss", SHT_NOBITS);
  begin_out(o, 16, tbss);
  define_abs("__tbss_start", dot);
  place(o, tbss);
  define_abs("__tbss_end", dot);
  end_out(o);
  o->align = MAX(o->align, 16);
  tls_align = MAX(outs[nout - 2]->align, o->align);
  define_abs("__tls_align", tls_align);
  tls_tcb = align_up(16, tls_align);
  dot = o->addr;

  o = new_out(".data", SHT_PROGBITS);
  begin_out(o, 16, data);
  place(o, data);
  end_out(o);

  // GOT（GNU ld は最初の入力ファイルに .got と .got.plt を作る。
  // .got の先頭は予約（_DYNAMIC の位置。静的リンクなので 0）、.got.plt は 3 項目の予約）。
  // GOT の項目も _GLOBAL_OFFSET_TABLE_ への参照もなければ作らない（GNU ld と同じ）
  collect_got();
  if (ngot || map_get(&symtab, "_GLOBAL_OFFSET_TABLE_")) {
    got_out = new_out(".got", SHT_PROGBITS);
    dot = align_up(dot, 8);
    got_out->addr = dot;
    got_out->align = 8;
    dot += 8 * (1 + ngot);
    end_out(got_out);
    gotplt_out = new_out(".got.plt", SHT_PROGBITS);
    dot = align_up(dot, 8);
    gotplt_out->addr = dot;
    gotplt_out->align = 8;
    dot += 24;
    end_out(gotplt_out);
    define_abs("_GLOBAL_OFFSET_TABLE_", got_out->addr);
  }

  // そのほかの孤立セクション（書き込める PROGBITS だけ。現れた順に、同じ名前をまとめる）
  for (int i = 0; i < nobj; i++) {
    for (int j = 1; j < objs[i]->nsect; j++) {
      InSection *s = &objs[i]->sects[j];
      if (s->placed || is_discarded(s) || s->type == SHT_GROUP || match_any(s->name, bss))
        continue;
      if (s->type != SHT_PROGBITS || !(s->flags & SHF_WRITE) || (s->flags & SHF_EXECINSTR))
        ld_error("%s: section %s is not handled by the layout", objs[i]->name, s->name);
      const char *pats[] = {s->name, NULL};
      o = new_out(s->name, SHT_PROGBITS);
      begin_out(o, 1, pats);
      place(o, pats);
      end_out(o);
    }
  }

  o = new_out(".bss", SHT_NOBITS);
  begin_out(o, 16, bss);
  define_abs("__bss_start", dot);
  place(o, bss);
  dot = align_up(dot, 16);
  define_abs("__bss_end", dot);
  end_out(o);

  o = new_out(".stack", SHT_NOBITS);
  begin_out(o, 16, none);
  dot += STACK_SIZE;
  define_abs("__stack_top", dot);
  end_out(o);

  // コア 1〜3 のスタック
  o = new_out(".stack_smp", SHT_NOBITS);
  begin_out(o, 16, none);
  define_abs("__stack_smp_base", dot);
  dot += 3 * STACK_SIZE;
  end_out(o);

  // コアごとの TLS の領域（os/arch/aarch64/tls.c）
  o = new_out(".tls_space", SHT_NOBITS);
  begin_out(o, 4096, none);
  define_abs("__tls_space", dot);
  dot += TLS_SPACE_SIZE;
  end_out(o);

  dot = align_up(dot, 4096);
  define_abs("__heap_start", dot);

  (void)none;
}

//
// リロケーション
//
uint64_t section_addr(InObj *o, int shndx) {
  if (shndx <= 0 || shndx >= o->nsect)
    ld_error("%s: bad section index %d", o->name, shndx);
  InSection *s = &o->sects[shndx];
  if (!s->placed)
    ld_error("%s: reference to discarded section %s", o->name, s->name);
  return s->addr;
}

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
