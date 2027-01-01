// 内蔵アセンブラ: 結果の保存と読み込み（Monocs のコンパイルのキャッシュ。os/slimcc/cache.c）

#include "asm_int.h"

//
// 保存と読み込み（Monocs のコンパイルのキャッシュ。os/slimcc/cache.c）
//
// 形式（リトルエンディアン。文字列は長さ u32 と中身、NULL は長さ 0xFFFFFFFF）:
//   "SLMO" u32 版
//   u32 セクションの数、各セクション: 名前、u32 type、u64 flags、i64 align、i64 size、u8 中身があるか、中身、
//     u32 リロケーションの数、各: i64 offset、i32 type、i64 addend、u8 宛先の種類（0 セクションの番号、
//     1 シンボルの番号、2 名前）、u32 番号か名前
//   u32 シンボルの数、各シンボル: 名前、i32 セクションの番号（-1 は未定義）、i64 value、i64 size、
//     u8 bind・type・vis、u8 印（variant_pcs、bind_set、defined、is_common、referenced）、i64 common_align、equ
// 読み込みは壊れた入力でも止まらないように、数と範囲を確かめる（壊れていれば NULL）
#define ASM_SAVE_VERSION 2   // 2: 終わりに行の表（2026-12-03）。1 も読める

static void put_u8(FILE *f, uint8_t v) { fputc(v, f); }

static void put_u32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

static void put_u64(FILE *f, uint64_t v) { fwrite(&v, 8, 1, f); }

static void put_str(FILE *f, const char *s) {
  if (!s) {
    put_u32(f, 0xFFFFFFFF);
    return;
  }
  uint32_t n = strlen(s);
  put_u32(f, n);
  fwrite(s, 1, n, f);
}

// 保存しなくてよい記号: 名前が .L で始まるローカルなもので、リロケーションから名前で参照されていないもの（2026-11-21。
// コンパイラが関数の中に作る分岐先のラベル .L.ir.N.M など。同じセクションの中の分岐はアセンブルのときに決まり、
// つなぐのに要らない。GNU as も .o の記号の表に入れない。vim のコンパイルのキャッシュ 22.7MB のうち 10MB 余りが
// これで、再起動の後の起動で SD カードから読んでいた）。関数名の表（slimcc_symbol_at）も .L を除くので変わらない
static bool save_drop_sym(AsmSymbol *s, HashMap *referenced) {
  return s->bind == ASM_STB_LOCAL && !strncmp(s->name, ".L", 2) && !hashmap_get(referenced, s->name);
}

bool asm_obj_save(AsmObj *o, FILE *f) {
  HashMap sects = {0}, syms = {0}, referenced = {0};
  bool ok = true;
  for (int i = 0; i < o->nsect; i++)
    ok &= hashmap_try_put(&sects, o->sects[i]->name, (void *)(intptr_t)(i + 1));
  for (int i = 0; i < o->nsect; i++)
    for (int j = 0; j < o->sects[i]->nrel; j++)
      if (!o->sects[i]->rels[j].is_section)
        ok &= hashmap_try_put(&referenced, o->sects[i]->rels[j].sym, (void *)1);
  int nkeep = 0;
  for (int i = 0; i < o->nsym; i++)
    if (!save_drop_sym(o->syms[i], &referenced))
      ok &= hashmap_try_put(&syms, o->syms[i]->name, (void *)(intptr_t)(++nkeep));
  if (!ok) {      // メモリが足りない
    free(sects.buckets);
    free(syms.buckets);
    free(referenced.buckets);
    return false;
  }
  fwrite("SLMO", 1, 4, f);
  put_u32(f, ASM_SAVE_VERSION);
  put_u32(f, o->nsect);
  for (int i = 0; i < o->nsect; i++) {
    AsmSection *s = o->sects[i];
    put_str(f, s->name);
    put_u32(f, s->type);
    put_u64(f, s->flags);
    put_u64(f, s->align);
    put_u64(f, s->size);
    put_u8(f, s->data != NULL);
    if (s->data)
      fwrite(s->data, 1, s->size, f);
    put_u32(f, s->nrel);
    for (int j = 0; j < s->nrel; j++) {
      AsmReloc *r = &s->rels[j];
      put_u64(f, r->offset);
      put_u32(f, r->type);
      put_u64(f, r->addend);
      intptr_t k = (intptr_t)hashmap_get(r->is_section ? &sects : &syms, r->sym);
      if (k) {
        put_u8(f, r->is_section ? 0 : 1);
        put_u32(f, k - 1);
      } else {
        put_u8(f, 2 | (r->is_section ? 4 : 0));
        put_str(f, r->sym);
      }
    }
  }
  put_u32(f, nkeep);
  for (int i = 0; i < o->nsym; i++) {
    AsmSymbol *s = o->syms[i];
    if (save_drop_sym(s, &referenced))
      continue;
    put_str(f, s->name);
    put_u32(f, s->sect ? (uint32_t)s->sect->index : 0xFFFFFFFF);
    put_u64(f, s->value);
    put_u64(f, s->size);
    put_u8(f, s->bind);
    put_u8(f, s->type);
    put_u8(f, s->vis);
    put_u8(f, s->variant_pcs | s->bind_set << 1 | s->defined << 2 | s->is_common << 3 | s->referenced << 4);
    put_u64(f, s->common_align);
    put_str(f, s->equ);
  }
  // 行の表（版 2）: ファイルの名前、セクションごとの項目
  put_u32(f, o->nlfile);
  for (int i = 0; i < o->nlfile; i++)
    put_str(f, o->lfiles[i]);
  for (int i = 0; i < o->nsect; i++) {
    AsmSection *s = o->sects[i];
    put_u32(f, s->nline);
    fwrite(s->lines, sizeof(AsmLine), s->nline, f);
  }
  free(sects.buckets);
  free(syms.buckets);
  free(referenced.buckets);
  return !ferror(f);
}

// 読む元（2026-11-20）: FILE か、メモリの上の [p, end)。Monocs は実行ファイル・コンパイルのキャッシュをメモリに読んでから
// 渡すので、メモリから直接読む（前は fmemopen の FILE から読み、picolibc の fread が 1 バイトずつ getc を呼んで、vim の
// 部品 8MB を読むのに約 2.5 秒かかった）
typedef struct {
  FILE *f;
  const unsigned char *p, *end;
} AsmRd;

static bool get_bytes(AsmRd *f, void *p, size_t n) {
  if (f->f)
    return fread(p, 1, n, f->f) == n;
  if ((size_t)(f->end - f->p) < n)
    return false;
  memcpy(p, f->p, n);
  f->p += n;
  return true;
}

static bool get_u32(AsmRd *f, uint32_t *v) { return get_bytes(f, v, 4); }

static bool get_u64(AsmRd *f, uint64_t *v) { return get_bytes(f, v, 8); }

static bool get_u8(AsmRd *f, uint8_t *v) {
  if (!f->f) {
    if (f->p == f->end)
      return false;
    *v = *f->p++;
    return true;
  }
  int c = fgetc(f->f);
  *v = c;
  return c != EOF;
}

#define ASM_LOAD_MAX (64 << 20)   // 1 つの数・文字列・中身の上限（壊れた入力で大きく確保しない）
#define ASM_LOAD_BSS_MAX (1LL << 32) // 中身のない配列（.bss）は、読むときに場所を取らないので、大きくてよい

static bool get_str(AsmRd *f, char **out) {
  uint32_t n;
  *out = NULL;
  if (!get_u32(f, &n))
    return false;
  if (n == 0xFFFFFFFF)
    return true;
  if (n > ASM_LOAD_MAX || !(*out = malloc(n + 1)))
    return false;
  (*out)[n] = '\0';
  return get_bytes(f, *out, n);
}

// 読み込みは、入力が壊れているとき・メモリが足りないときに false（asm_obj_load_rd が片付けて NULL を返す）。
// リロケーションの宛先は、シンボル・セクションを読んでから名前を入れる（番号で覚えておく）
typedef struct {
  AsmReloc *r;
  uint32_t idx;
  bool is_sect;
} PendingRel;

typedef struct {
  AsmRd *f;
  AsmObj *o;
  PendingRel *pend;
  int npend, cappend;
} AsmLoader;

static bool add_pending(AsmLoader *l, AsmReloc *r, uint32_t idx, bool is_sect) {
  if (l->npend == l->cappend) {
    int cap = l->cappend ? l->cappend * 2 : 64;
    PendingRel *p = realloc(l->pend, sizeof(PendingRel) * cap);
    if (!p)
      return false;
    l->pend = p;
    l->cappend = cap;
  }
  l->pend[l->npend++] = (PendingRel){r, idx, is_sect};
  return true;
}

static bool load_reloc(AsmLoader *l, AsmReloc *r) {
  AsmRd *f = l->f;
  uint64_t ofs, addend;
  uint32_t type, idx;
  uint8_t kind;
  if (!get_u64(f, &ofs) || !get_u32(f, &type) || !get_u64(f, &addend) || !get_u8(f, &kind))
    return false;
  r->offset = ofs;
  r->type = type;
  r->addend = addend;
  if (kind & 2) {               // 名前で
    char *name;
    if (!get_str(f, &name) || !name) {
      free(name);
      return false;
    }
    AsmObj *o = l->o;
    char **strs = realloc(o->strs, sizeof(char *) * (o->nstr + 1));
    if (!strs) {
      free(name);
      return false;
    }
    o->strs = strs;
    o->strs[o->nstr++] = name;
    r->sym = name;
    r->is_section = kind & 4;
    return true;
  }
  if (!get_u32(f, &idx))
    return false;
  r->is_section = kind == 0;    // セクションの番号か、シンボルの番号
  return add_pending(l, r, idx, kind == 0);
}

static bool load_section(AsmLoader *l, AsmSection *s) {
  AsmRd *f = l->f;
  uint64_t flags, align, size;
  uint8_t has;
  if (!get_str(f, &s->name) || !s->name || !get_u32(f, &s->type) || !get_u64(f, &flags) ||
      !get_u64(f, &align) || !get_u64(f, &size) || !get_u8(f, &has) ||
      size > (has ? ASM_LOAD_MAX : ASM_LOAD_BSS_MAX))
    return false;
  s->flags = flags;
  s->align = align;
  s->size = s->cap = size;
  if (has) {
    s->data = malloc(size ? size : 1);
    if (!s->data || !get_bytes(f, s->data, size))
      return false;
  }
  uint32_t nrel;
  if (!get_u32(f, &nrel) || nrel > ASM_LOAD_MAX / 16)
    return false;
  s->rels = calloc(nrel ? nrel : 1, sizeof(AsmReloc));
  if (!s->rels)
    return false;
  s->nrel = s->caprel = nrel;
  for (uint32_t j = 0; j < nrel; j++)
    if (!load_reloc(l, &s->rels[j]))
      return false;
  return true;
}

static bool load_symbol(AsmLoader *l, AsmSymbol *s) {
  AsmRd *f = l->f;
  uint32_t sect;
  uint64_t value, size, calign;
  uint8_t bits;
  if (!get_str(f, &s->name) || !s->name || !get_u32(f, &sect) || !get_u64(f, &value) ||
      !get_u64(f, &size) || !get_u8(f, &s->bind) || !get_u8(f, &s->type) || !get_u8(f, &s->vis) ||
      !get_u8(f, &bits) || !get_u64(f, &calign) || !get_str(f, &s->equ) ||
      !(sect == 0xFFFFFFFF || sect < (uint32_t)l->o->nsect))
    return false;
  s->sect = sect == 0xFFFFFFFF ? NULL : l->o->sects[sect];
  s->value = value;
  s->size = size;
  s->common_align = calign;
  s->variant_pcs = bits & 1;
  s->bind_set = bits >> 1 & 1;
  s->defined = bits >> 2 & 1;
  s->is_common = bits >> 3 & 1;
  s->referenced = bits >> 4 & 1;
  return true;
}

static bool load_sections(AsmLoader *l) {
  AsmObj *o = l->o;
  uint32_t n;
  if (!get_u32(l->f, &n) || n > ASM_LOAD_MAX / 64)
    return false;
  o->sects = calloc(n ? n : 1, sizeof(AsmSection *));
  if (!o->sects)
    return false;
  o->capsect = n;
  for (uint32_t i = 0; i < n; i++) {
    AsmSection *s = calloc(1, sizeof(AsmSection));
    if (!s)
      return false;
    o->sects[o->nsect++] = s;
    s->index = i;
    if (!load_section(l, s))
      return false;
  }
  return true;
}

static bool load_symbols(AsmLoader *l) {
  AsmObj *o = l->o;
  uint32_t n;
  if (!get_u32(l->f, &n) || n > ASM_LOAD_MAX / 64)
    return false;
  o->syms = calloc(n ? n : 1, sizeof(AsmSymbol *));
  if (!o->syms)
    return false;
  o->capsym = n;
  for (uint32_t i = 0; i < n; i++) {
    AsmSymbol *s = calloc(1, sizeof(AsmSymbol));
    if (!s)
      return false;
    o->syms[o->nsym++] = s;
    if (!load_symbol(l, s))
      return false;
  }
  return true;
}

static bool resolve_pending(AsmLoader *l) {
  AsmObj *o = l->o;
  for (int i = 0; i < l->npend; i++) {
    PendingRel *p = &l->pend[i];
    if (p->idx >= (uint32_t)(p->is_sect ? o->nsect : o->nsym))
      return false;
    p->r->sym = p->is_sect ? o->sects[p->idx]->name : o->syms[p->idx]->name;
  }
  return true;
}

// 行の表（版 2 から）
static bool load_lines(AsmRd *f, AsmObj *o) {
  uint32_t nf;
  if (!get_u32(f, &nf) || nf > ASM_LOAD_MAX / 4)
    return false;
  if (nf)
    o->lfiles = calloc(nf, sizeof(char *));
  if (nf && !o->lfiles)
    return false;
  for (uint32_t i = 0; i < nf; i++) {
    o->nlfile = i + 1;
    if (!get_str(f, &o->lfiles[i]))
      return false;
  }
  for (int i = 0; i < o->nsect; i++) {
    AsmSection *s = o->sects[i];
    uint32_t nl;
    if (!get_u32(f, &nl) || nl > ASM_LOAD_MAX / sizeof(AsmLine))
      return false;
    if (!nl)
      continue;
    s->lines = malloc(sizeof(AsmLine) * nl);
    if (!s->lines || !get_bytes(f, s->lines, sizeof(AsmLine) * nl))
      return false;
    s->nline = s->capline = nl;
  }
  return true;
}

static AsmObj *asm_obj_load_rd(AsmRd *f) {
  char magic[4];
  uint32_t ver;
  if (!get_bytes(f, magic, 4) || memcmp(magic, "SLMO", 4) || !get_u32(f, &ver) || ver < 1 || ver > ASM_SAVE_VERSION)
    return NULL;
  AsmLoader l = {.f = f, .o = calloc(1, sizeof(AsmObj))};
  if (!l.o)
    return NULL;
  bool ok = load_sections(&l) && load_symbols(&l) && resolve_pending(&l) && (ver < 2 || load_lines(f, l.o));
  free(l.pend);
  if (!ok) {
    asm_free(l.o);
    return NULL;
  }
  return l.o;
}

AsmObj *asm_obj_load(FILE *in) {
  AsmRd r = {in, NULL, NULL};
  return asm_obj_load_rd(&r);
}

AsmObj *asm_obj_load_mem(const void *p, size_t n) {
  AsmRd r = {NULL, p, (const unsigned char *)p + n};
  return asm_obj_load_rd(&r);
}
