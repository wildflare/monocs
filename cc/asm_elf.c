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

void asm_write_elf(AsmObj *o, FILE *out) {
  Buf file = {0}, shstr = {0}, str = {0}, symtab = {0};
  buf_le(&shstr, 0, 1);
  buf_le(&str, 0, 1);

  int nsect = o->nsect;
  // セクション番号: 内容のあるセクションは 1 から
  int first_rela = 1 + nsect;
  int nrela = 0;
  for (int i = 0; i < nsect; i++)
    if (o->sects[i]->nrel)
      nrela++;
  int symtab_idx = first_rela + nrela;
  int strtab_idx = symtab_idx + 1;
  int shstrtab_idx = symtab_idx + 2;
  int shnum = shstrtab_idx + 1;
  Shdr *sh = calloc(shnum, sizeof(Shdr));

  // リロケーションが名前で参照するシンボル
  // （アセンブルした直後なら、記号の rel_named で決める。名前の表を作らず、記号ごとに引かない。2026-11-27）
  HashMap by_name = {0};
  for (int i = 0; i < nsect && !o->named_marked; i++)
    for (int j = 0; j < o->sects[i]->nrel; j++)
      if (!o->sects[i]->rels[j].is_section)
        hashmap_put(&by_name, o->sects[i]->rels[j].sym, (void *)1);

  // シンボル表
  HashMap symidx = {0};
  int nsyms = 0;
  buf_zero(&symtab, 24);
  nsyms++;
  for (int i = 0; i < nsect; i++) {
    // st_name、st_info、st_other、st_shndx、st_value、st_size
    buf_le(&symtab, 0, 4);
    buf_le(&symtab, ELF_STT_SECTION, 1);
    buf_le(&symtab, 0, 1);
    buf_le(&symtab, 1 + i, 2);
    buf_le(&symtab, 0, 8);
    buf_le(&symtab, 0, 8);
    nsyms++;
  }
  int first_global = 0;
  for (int pass = 0; pass < 2; pass++) {
    if (pass == 1)
      first_global = nsyms;
    for (int i = 0; i < o->nsym; i++) {
      AsmSymbol *s = o->syms[i];
      if (!is_elf_symbol(s, &by_name, o->named_marked))
        continue;
      bool local = s->defined && !s->is_common && s->bind == ASM_STB_LOCAL;
      if (local != (pass == 0))
        continue;
      uint16_t shndx = s->is_common ? ELF_SHN_COMMON : !s->defined ? 0
                     : s->sect ? 1 + s->sect->index : ELF_SHN_ABS;
      uint8_t bind = local ? ASM_STB_LOCAL : (s->bind == ASM_STB_WEAK ? ASM_STB_WEAK : ASM_STB_GLOBAL);
      buf_le(&symtab, strtab_add(&str, s->name), 4);
      buf_le(&symtab, (bind << 4) | s->type, 1);
      buf_le(&symtab, s->vis | (s->variant_pcs ? 0x80 : 0), 1);
      buf_le(&symtab, shndx, 2);
      buf_le(&symtab, s->is_common ? s->common_align : s->value, 8);
      buf_le(&symtab, s->size, 8);
      hashmap_put(&symidx, s->name, (void *)(intptr_t)nsyms);
      nsyms++;
    }
  }

  // ELF ヘッダーは最後に書き直す
  buf_zero(&file, 64);

  for (int i = 0; i < nsect; i++) {
    AsmSection *sec = o->sects[i];
    Shdr *h = &sh[1 + i];
    h->name = strtab_add(&shstr, sec->name);
    h->type = sec->type;
    h->flags = sec->flags;
    h->align = sec->align;
    h->size = sec->size;
    if (sec->type != ASM_SHT_NOBITS) {
      buf_align(&file, MAX(sec->align, 1));
      h->offset = file.len;
      buf_put(&file, sec->data, sec->size);
    } else {
      h->offset = file.len;
    }
  }

  int ri = first_rela;
  for (int i = 0; i < nsect; i++) {
    AsmSection *sec = o->sects[i];
    if (!sec->nrel)
      continue;
    Shdr *h = &sh[ri++];
    char *rela_name = format(".rela%s", sec->name);
    h->name = strtab_add(&shstr, rela_name);
    free(rela_name);
    h->type = ELF_SHT_RELA;
    h->flags = ELF_SHF_INFO_LINK;
    h->link = symtab_idx;
    h->info = 1 + i;
    h->align = 8;
    h->entsize = 24;
    buf_align(&file, 8);
    h->offset = file.len;
    for (int j = 0; j < sec->nrel; j++) {
      AsmReloc *r = &sec->rels[j];
      uint64_t sidx;
      if (r->is_section) {
        sidx = 1 + asm_find_section(r->sym)->index;
      } else {
        void *v = hashmap_get(&symidx, r->sym);
        if (!v)
          error("assembler: symbol '%s' is not in the symbol table", r->sym);
        sidx = (intptr_t)v;
      }
      buf_le(&file, r->offset, 8);
      buf_le(&file, (sidx << 32) | (uint32_t)r->type, 8);
      buf_le(&file, r->addend, 8);
    }
    h->size = file.len - h->offset;
  }

  Shdr *h = &sh[symtab_idx];
  h->name = strtab_add(&shstr, ".symtab");
  h->type = ELF_SHT_SYMTAB;
  h->link = strtab_idx;
  h->info = first_global;
  h->align = 8;
  h->entsize = 24;
  buf_align(&file, 8);
  h->offset = file.len;
  h->size = symtab.len;
  buf_put(&file, symtab.buf, symtab.len);

  h = &sh[strtab_idx];
  h->name = strtab_add(&shstr, ".strtab");
  h->type = ELF_SHT_STRTAB;
  h->align = 1;
  h->offset = file.len;
  h->size = str.len;
  buf_put(&file, str.buf, str.len);

  h = &sh[shstrtab_idx];
  h->name = strtab_add(&shstr, ".shstrtab");
  h->type = ELF_SHT_STRTAB;
  h->align = 1;
  h->offset = file.len;
  h->size = shstr.len;
  buf_put(&file, shstr.buf, shstr.len);

  buf_align(&file, 8);
  uint64_t shoff = file.len;
  for (int i = 0; i < shnum; i++) {
    buf_le(&file, sh[i].name, 4);
    buf_le(&file, sh[i].type, 4);
    buf_le(&file, sh[i].flags, 8);
    buf_le(&file, 0, 8); // sh_addr
    buf_le(&file, sh[i].offset, 8);
    buf_le(&file, sh[i].size, 8);
    buf_le(&file, sh[i].link, 4);
    buf_le(&file, sh[i].info, 4);
    buf_le(&file, sh[i].align, 8);
    buf_le(&file, sh[i].entsize, 8);
  }

  // ELF ヘッダー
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
  buf_le(&eh, shnum, 2);          // e_shnum
  buf_le(&eh, shstrtab_idx, 2);   // e_shstrndx
  memcpy(file.buf, eh.buf, 64);

  fwrite(file.buf, 1, file.len, out);
  free(file.buf);
  free(eh.buf);
  free(shstr.buf);
  free(str.buf);
  free(symtab.buf);
  free(sh);
  free(symidx.buckets);
  free(by_name.buckets);
}
