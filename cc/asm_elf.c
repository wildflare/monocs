// 内蔵アセンブラ: ELF の .o の書き出しと、比べる試験用の出力

#include "asm_int.h"

//
// 比較用の出力（GNU as の .o を同じ形式にする test-a64/objdump.py と比べる）
//
static int cmp_sect(const void *a, const void *b) {
  return strcmp((*(AsmSection **)a)->name, (*(AsmSection **)b)->name);
}

static int cmp_sym(const void *a, const void *b) {
  return strcmp((*(AsmSymbol **)a)->name, (*(AsmSymbol **)b)->name);
}

static int cmp_rel(const void *a, const void *b) {
  int64_t x = ((AsmReloc *)a)->offset, y = ((AsmReloc *)b)->offset;
  return x < y ? -1 : x > y;
}

static bool is_output_symbol(AsmSymbol *s) {
  if (has_prefix(s->name, ".L"))
    return false;
  if (s->defined)
    return true;
  return s->referenced || s->bind_set;
}

void asm_dump(AsmObj *o, FILE *out) {
  AsmSection **sects = malloc(sizeof(*sects) * o->nsect);
  memcpy(sects, o->sects, sizeof(*sects) * o->nsect);
  qsort(sects, o->nsect, sizeof(*sects), cmp_sect);

  for (int i = 0; i < o->nsect; i++) {
    AsmSection *sec = sects[i];
    if (sec->size == 0 && sec->nrel == 0 && !has_prefix(sec->name, ".note"))
      continue;
    fprintf(out, "section %s type=%u flags=0x%" PRIx64 " align=%" PRIi64 " size=%" PRIi64 "\n",
            sec->name, sec->type, sec->flags, sec->align, sec->size);
    if (sec->type != ASM_SHT_NOBITS) {
      for (int64_t j = 0; j < sec->size; j += 32) {
        fprintf(out, "  data %06" PRIx64 " ", j);
        for (int64_t k = j; k < j + 32 && k < sec->size; k++)
          fprintf(out, "%02x", sec->data[k]);
        fprintf(out, "\n");
      }
    }
    qsort(sec->rels, sec->nrel, sizeof(AsmReloc), cmp_rel);
    for (int j = 0; j < sec->nrel; j++) {
      AsmReloc *r = &sec->rels[j];
      fprintf(out, "  reloc %06" PRIx64 " %d %s%s%s %+" PRIi64 "\n", r->offset, r->type,
              r->is_section ? "[" : "", r->sym, r->is_section ? "]" : "", r->addend);
    }
  }

  AsmSymbol **syms = malloc(sizeof(*syms) * (o->nsym + 1));
  int n = 0;
  for (int i = 0; i < o->nsym; i++)
    if (is_output_symbol(o->syms[i]))
      syms[n++] = o->syms[i];
  qsort(syms, n, sizeof(*syms), cmp_sym);
  for (int i = 0; i < n; i++) {
    AsmSymbol *s = syms[i];
    const char *sect = s->is_common ? "*COM*" : !s->defined ? "*UND*" : s->sect ? s->sect->name : "*ABS*";
    fprintf(out, "symbol %s bind=%d type=%d vis=%d sect=%s value=%" PRIi64 " size=%" PRIi64 "\n",
            s->name, s->bind, s->type, s->vis | (s->variant_pcs ? 0x80 : 0), sect, s->is_common ? s->common_align : s->value,
            s->size);
  }
  free(sects);
  free(syms);
}

//
// ELF の .o（ELF64、リトルエンディアン、ET_REL、EM_AARCH64）の書き出し
// 出典: System V ABI の ELF の章（gABI）、AAELF64
//
// セクションの並び: [0] NULL、内容のあるセクション、.rela.*、.symtab、.strtab、.shstrtab
// シンボルの並び: [0] NULL、セクションシンボル、ローカルなシンボル、グローバル・weak なシンボル
#define ELF_SHT_SYMTAB 2
#define ELF_SHT_STRTAB 3
#define ELF_SHT_RELA 4
#define ELF_SHF_INFO_LINK 0x40
#define ELF_SHN_ABS 0xFFF1
#define ELF_SHN_COMMON 0xFFF2
#define ELF_STT_SECTION 3
#define ELF_EM_AARCH64 183

typedef struct {
  char *buf;
  size_t len;
  size_t cap;
} Buf;

static void buf_put(Buf *b, const void *p, size_t n) {
  if (b->len + n > b->cap) {
    b->cap = MAX(b->cap * 2, b->len + n + 1024);
    b->buf = realloc(b->buf, b->cap);
  }
  if (n)
    memcpy(b->buf + b->len, p, n);   // n が 0 のとき p は NULL のことがある
  b->len += n;
}

static void buf_le(Buf *b, uint64_t v, int n) {
  uint8_t t[8];
  for (int i = 0; i < n; i++)
    t[i] = v >> (8 * i);
  buf_put(b, t, n);
}

static void buf_zero(Buf *b, size_t n) {
  for (size_t i = 0; i < n; i++)
    buf_le(b, 0, 1);
}

static void buf_align(Buf *b, size_t align) {
  while (b->len % align)
    buf_le(b, 0, 1);
}

static uint32_t strtab_add(Buf *b, const char *s) {
  if (!*s)
    return 0;
  uint32_t ofs = b->len;
  buf_put(b, s, strlen(s) + 1);
  return ofs;
}

typedef struct {
  uint32_t name, type;
  uint64_t flags, offset, size;
  uint32_t link, info;
  uint64_t align, entsize;
} Shdr;

// シンボル表に入れるか。.L で始まるシンボルは、リロケーションが名前で参照するときだけ入れる
static bool is_elf_symbol(AsmSymbol *s, HashMap *by_name, bool marked) {
  if (has_prefix(s->name, ".L"))
    return marked ? s->rel_named : hashmap_get(by_name, s->name) != NULL;
  if (s->defined)
    return true;
  return s->referenced || s->bind_set;
}

// 書いている間の状態
typedef struct {
  AsmObj *o;
  Buf file, shstr, str, symtab;
  Shdr *sh;
  int shnum, first_rela, symtab_idx, strtab_idx, shstrtab_idx;
  HashMap symidx;     // シンボルの名前 → シンボル表の番号
  int nsyms, first_global;
} ElfOut;

static void put_symbol(ElfOut *w, uint32_t name, uint8_t info, uint8_t other, uint16_t shndx, uint64_t value,
                       uint64_t size) {
  buf_le(&w->symtab, name, 4);
  buf_le(&w->symtab, info, 1);
  buf_le(&w->symtab, other, 1);
  buf_le(&w->symtab, shndx, 2);
  buf_le(&w->symtab, value, 8);
  buf_le(&w->symtab, size, 8);
  w->nsyms++;
}

// シンボル表の、ローカル（local が真）かグローバルの部分
static void put_symbols(ElfOut *w, HashMap *by_name, bool local) {
  AsmObj *o = w->o;
  for (int i = 0; i < o->nsym; i++) {
    AsmSymbol *s = o->syms[i];
    if (!is_elf_symbol(s, by_name, o->named_marked))
      continue;
    if ((s->defined && !s->is_common && s->bind == ASM_STB_LOCAL) != local)
      continue;
    uint16_t shndx = s->is_common ? ELF_SHN_COMMON : !s->defined ? 0
                   : s->sect ? 1 + s->sect->index : ELF_SHN_ABS;
    uint8_t bind = local ? ASM_STB_LOCAL : (s->bind == ASM_STB_WEAK ? ASM_STB_WEAK : ASM_STB_GLOBAL);
    hashmap_put(&w->symidx, s->name, (void *)(intptr_t)w->nsyms);
    put_symbol(w, strtab_add(&w->str, s->name), (bind << 4) | s->type, s->vis | (s->variant_pcs ? 0x80 : 0), shndx,
               s->is_common ? s->common_align : s->value, s->size);
  }
}

static void make_symtab(ElfOut *w) {
  AsmObj *o = w->o;
  // リロケーションが名前で参照するシンボル
  // （アセンブルした直後なら、記号の rel_named で決める。名前の表を作らず、記号ごとに引かない。2026-11-27）
  HashMap by_name = {0};
  for (int i = 0; i < o->nsect && !o->named_marked; i++)
    for (int j = 0; j < o->sects[i]->nrel; j++)
      if (!o->sects[i]->rels[j].is_section)
        hashmap_put(&by_name, o->sects[i]->rels[j].sym, (void *)1);

  put_symbol(w, 0, 0, 0, 0, 0, 0);
  for (int i = 0; i < o->nsect; i++)
    put_symbol(w, 0, ELF_STT_SECTION, 0, 1 + i, 0, 0);
  put_symbols(w, &by_name, true);
  w->first_global = w->nsyms;
  put_symbols(w, &by_name, false);
  free(by_name.buckets);
}

static void put_section(ElfOut *w, Shdr *h, const AsmSection *sec) {
  h->name = strtab_add(&w->shstr, sec->name);
  h->type = sec->type;
  h->flags = sec->flags;
  h->align = sec->align;
  h->size = sec->size;
  if (sec->type == ASM_SHT_NOBITS) {
    h->offset = w->file.len;
    return;
  }
  buf_align(&w->file, MAX(sec->align, 1));
  h->offset = w->file.len;
  buf_put(&w->file, sec->data, sec->size);
}

// i 番目のセクションの .rela
static void put_rela(ElfOut *w, Shdr *h, int i) {
  AsmSection *sec = w->o->sects[i];
  char *name = format(".rela%s", sec->name);
  h->name = strtab_add(&w->shstr, name);
  free(name);
  h->type = ELF_SHT_RELA;
  h->flags = ELF_SHF_INFO_LINK;
  h->link = w->symtab_idx;
  h->info = 1 + i;
  h->align = 8;
  h->entsize = 24;
  buf_align(&w->file, 8);
  h->offset = w->file.len;
  for (int j = 0; j < sec->nrel; j++) {
    AsmReloc *r = &sec->rels[j];
    uint64_t sidx;
    if (r->is_section) {
      sidx = 1 + asm_find_section(r->sym)->index;
    } else {
      sidx = (intptr_t)hashmap_get(&w->symidx, r->sym);
      if (!sidx)
        error("assembler: symbol '%s' is not in the symbol table", r->sym);
    }
    buf_le(&w->file, r->offset, 8);
    buf_le(&w->file, (sidx << 32) | (uint32_t)r->type, 8);
    buf_le(&w->file, r->addend, 8);
  }
  h->size = w->file.len - h->offset;
}

// シンボル表・文字列の表
static void put_table(ElfOut *w, int idx, const char *name, uint32_t type, const Buf *data) {
  Shdr *h = &w->sh[idx];
  h->name = strtab_add(&w->shstr, name);   // .shstrtab なら、自分の名前も入った後の大きさを書く
  h->type = type;
  h->align = type == ELF_SHT_SYMTAB ? 8 : 1;
  buf_align(&w->file, h->align);
  h->offset = w->file.len;
  h->size = data->len;
  buf_put(&w->file, data->buf, data->len);
}

static void put_section_headers(ElfOut *w) {
  for (int i = 0; i < w->shnum; i++) {
    const Shdr *h = &w->sh[i];
    buf_le(&w->file, h->name, 4);
    buf_le(&w->file, h->type, 4);
    buf_le(&w->file, h->flags, 8);
    buf_le(&w->file, 0, 8); // sh_addr
    buf_le(&w->file, h->offset, 8);
    buf_le(&w->file, h->size, 8);
    buf_le(&w->file, h->link, 4);
    buf_le(&w->file, h->info, 4);
    buf_le(&w->file, h->align, 8);
    buf_le(&w->file, h->entsize, 8);
  }
}

// ファイルの頭に取っておいた 64 バイトに書く
static void fill_elf_header(ElfOut *w, uint64_t shoff) {
  Buf eh = {0};
  static const uint8_t ident[16] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0};
  buf_put(&eh, ident, 16);
  buf_le(&eh, 1, 2);              // e_type: ET_REL
  buf_le(&eh, ELF_EM_AARCH64, 2); // e_machine
  buf_le(&eh, 1, 4);              // e_version
  buf_le(&eh, 0, 8);              // e_entry
  buf_le(&eh, 0, 8);              // e_phoff
  buf_le(&eh, shoff, 8);          // e_shoff
  buf_le(&eh, 0, 4);              // e_flags
  buf_le(&eh, 64, 2);             // e_ehsize
  buf_le(&eh, 0, 2);              // e_phentsize
  buf_le(&eh, 0, 2);              // e_phnum
  buf_le(&eh, 64, 2);             // e_shentsize
  buf_le(&eh, w->shnum, 2);       // e_shnum
  buf_le(&eh, w->shstrtab_idx, 2); // e_shstrndx
  memcpy(w->file.buf, eh.buf, 64);
  free(eh.buf);
}

void asm_write_elf(AsmObj *o, FILE *out) {
  ElfOut w = {.o = o};
  buf_le(&w.shstr, 0, 1);
  buf_le(&w.str, 0, 1);

  // セクション番号: 内容のあるセクションは 1 から、その後ろに .rela、最後に表 3 つ
  int nrela = 0;
  for (int i = 0; i < o->nsect; i++)
    if (o->sects[i]->nrel)
      nrela++;
  w.first_rela = 1 + o->nsect;
  w.symtab_idx = w.first_rela + nrela;
  w.strtab_idx = w.symtab_idx + 1;
  w.shstrtab_idx = w.symtab_idx + 2;
  w.shnum = w.shstrtab_idx + 1;
  w.sh = calloc(w.shnum, sizeof(Shdr));

  make_symtab(&w);

  buf_zero(&w.file, 64);   // ELF ヘッダーは最後に書く
  for (int i = 0; i < o->nsect; i++)
    put_section(&w, &w.sh[1 + i], o->sects[i]);
  int ri = w.first_rela;
  for (int i = 0; i < o->nsect; i++)
    if (o->sects[i]->nrel)
      put_rela(&w, &w.sh[ri++], i);

  put_table(&w, w.symtab_idx, ".symtab", ELF_SHT_SYMTAB, &w.symtab);
  w.sh[w.symtab_idx].link = w.strtab_idx;
  w.sh[w.symtab_idx].info = w.first_global;
  w.sh[w.symtab_idx].entsize = 24;
  put_table(&w, w.strtab_idx, ".strtab", ELF_SHT_STRTAB, &w.str);
  put_table(&w, w.shstrtab_idx, ".shstrtab", ELF_SHT_STRTAB, &w.shstr);

  buf_align(&w.file, 8);
  uint64_t shoff = w.file.len;
  put_section_headers(&w);
  fill_elf_header(&w, shoff);

  fwrite(w.file.buf, 1, w.file.len, out);
  free(w.file.buf);
  free(w.shstr.buf);
  free(w.str.buf);
  free(w.symtab.buf);
  free(w.sh);
  free(w.symidx.buckets);
}
