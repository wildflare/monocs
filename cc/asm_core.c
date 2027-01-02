// 内蔵アセンブラ: 一時的なメモリ、セクション、シンボル

#include "asm_int.h"

//
// 一時的なメモリ（asm_assemble の終わりにまとめて解放する）
//

// 一時的な確保は大きな塊から切り出し、最後にまとめて捨てる（文の解析で小さな確保が非常に多く、
// 1 つずつ malloc すると遅い。複数のコアが同時にアセンブルすると、共有のヒープのロックで特に遅くなる）
#define TMP_CHUNK (64 * 1024)

typedef struct TmpBlock TmpBlock;
struct TmpBlock {
  TmpBlock *next;
  size_t used, cap;
  _Alignas(16) char data[];
};

TLS static TmpBlock *tmp_blocks;

void *tmp_alloc(size_t size) {
  size = (size + 15) & ~(size_t)15;
  if (!tmp_blocks || tmp_blocks->used + size > tmp_blocks->cap) {
    size_t cap = size > TMP_CHUNK / 4 ? size : TMP_CHUNK;
    TmpBlock *b = malloc(sizeof(TmpBlock) + cap);
    if (!b)
      error("out of memory");
    b->used = 0;
    b->cap = cap;
    if (cap != TMP_CHUNK && tmp_blocks) {
      // 大きいものは専用の塊にし、今の塊の残りは使い続ける
      b->next = tmp_blocks->next;
      tmp_blocks->next = b;
      b->used = size;
      return b->data;
    }
    b->next = tmp_blocks;
    tmp_blocks = b;
  }
  void *p = tmp_blocks->data + tmp_blocks->used;
  tmp_blocks->used += size;
  return p;
}

void tmp_free_all(void) {
  while (tmp_blocks) {
    TmpBlock *next = tmp_blocks->next;
    free(tmp_blocks);
    tmp_blocks = next;
  }
}

FMTCHK(1, 2)
char *tmp_format(const char *fmt, ...) {
  // ふつうは slimcc_vformat で 1 回（picolibc の vsnprintf を 2 回通さない。2026-11-16）
  char buf[256];
  bool ok;
  va_list ap;
  va_start(ap, fmt);
  int n = slimcc_vformat(buf, sizeof(buf), fmt, ap, &ok);
  va_end(ap);
  if (ok && n < (int)sizeof(buf)) {
    char *p = tmp_alloc(n + 1);
    memcpy(p, buf, n + 1);
    return p;
  }
  va_start(ap, fmt);
  n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  char *p = tmp_alloc(n + 1);
  va_start(ap, fmt);
  vsnprintf(p, n + 1, fmt, ap);
  va_end(ap);
  return p;
}

TLS AsmObj *asm_out;
TLS AsmSection *asm_cur_sect;
TLS const char *asm_src_name;
TLS int asm_src_line;
TLS HashMap asm_symmap;
TLS HashMap asm_sectmap;

FMTCHK(1, 2)
NORETURN void asm_error(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "%s:%d: assembler: ", asm_src_name, asm_src_line);
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
  cleanup_exit(1);
}

//
// セクション
//

// 名前から決まる既定の型・フラグ（GNU as の「特別なセクション」と同じ）
static void section_defaults(const char *name, uint32_t *type, uint64_t *flags) {
  *type = ASM_SHT_PROGBITS;
  *flags = 0;
  if (!strcmp(name, ".text") || has_prefix(name, ".text."))
    *flags = ASM_SHF_ALLOC | ASM_SHF_EXECINSTR;
  else if (!strcmp(name, ".data") || has_prefix(name, ".data."))
    *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE;
  else if (!strcmp(name, ".bss") || has_prefix(name, ".bss."))
    *type = ASM_SHT_NOBITS, *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE;
  else if (!strcmp(name, ".rodata") || has_prefix(name, ".rodata."))
    *flags = ASM_SHF_ALLOC;
  else if (!strcmp(name, ".tdata") || has_prefix(name, ".tdata."))
    *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE | ASM_SHF_TLS;
  else if (!strcmp(name, ".tbss") || has_prefix(name, ".tbss."))
    *type = ASM_SHT_NOBITS, *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE | ASM_SHF_TLS;
  else if (!strcmp(name, ".init_array") || has_prefix(name, ".init_array."))
    *type = ASM_SHT_INIT_ARRAY, *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE;
  else if (!strcmp(name, ".fini_array") || has_prefix(name, ".fini_array."))
    *type = ASM_SHT_FINI_ARRAY, *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE;
  else if (!strcmp(name, ".preinit_array"))
    *type = ASM_SHT_PREINIT_ARRAY, *flags = ASM_SHF_ALLOC | ASM_SHF_WRITE;
  else if (has_prefix(name, ".note"))
    *type = ASM_SHT_NOTE;
}

AsmSection *asm_get_section(const char *name) {
  AsmSection *sec = asm_find_section(name);
  if (sec)
    return sec;
  sec = calloc(1, sizeof(AsmSection));
  sec->name = strdup(name);
  sec->align = 1;
  section_defaults(name, &sec->type, &sec->flags);
  if (sec->flags & ASM_SHF_EXECINSTR)
    sec->align = 4;
  if (asm_out->nsect == asm_out->capsect)
    GrowArr(asm_out->sects, &asm_out->capsect);
  sec->index = asm_out->nsect;
  asm_out->sects[asm_out->nsect++] = sec;
  hashmap_put(&asm_sectmap, sec->name, sec);
  return sec;
}

static void reserve(AsmSection *sec, int64_t n) {
  if (sec->type == ASM_SHT_NOBITS)
    return;
  if (sec->size + n > sec->cap) {
    int64_t cap = MAX(sec->cap * 2, sec->size + n + 256);
    sec->data = realloc(sec->data, cap);
    memset(sec->data + sec->cap, 0, cap - sec->cap);
    sec->cap = cap;
  }
}

void emit_bytes(const void *p, int64_t n) {
  if (asm_cur_sect->type == ASM_SHT_NOBITS) {
    for (int64_t i = 0; i < n; i++)
      if (((const uint8_t *)p)[i])
        asm_error("non-zero data in a nobits section");
    asm_cur_sect->size += n;
    return;
  }
  reserve(asm_cur_sect, n);
  memcpy(asm_cur_sect->data + asm_cur_sect->size, p, n);
  asm_cur_sect->size += n;
}

void emit_zero(int64_t n) {
  if (n < 0)
    asm_error("negative size");
  reserve(asm_cur_sect, n);
  asm_cur_sect->size += n;
}

void do_align(int64_t align, bool fill_nop) {
  if (align <= 0 || (align & (align - 1)))
    asm_error("alignment must be a power of 2");
  asm_cur_sect->align = MAX(asm_cur_sect->align, align);
  int64_t pad = align_to(asm_cur_sect->size, align) - asm_cur_sect->size;
  if (fill_nop && (asm_cur_sect->flags & ASM_SHF_EXECINSTR) && asm_cur_sect->size % 4 == 0) {
    for (; pad >= 4; pad -= 4)
      emit32(ASM_NOP);
  }
  emit_zero(pad);
}

//
// シンボル
//
AsmSymbol *asm_get_symbol(const char *name) {
  AsmSymbol *sym = hashmap_get(&asm_symmap, name);
  if (sym)
    return sym;
  sym = calloc(1, sizeof(AsmSymbol));
  sym->name = strdup(name);
  if (asm_out->nsym == asm_out->capsym)
    GrowArr(asm_out->syms, &asm_out->capsym);
  asm_out->syms[asm_out->nsym++] = sym;
  hashmap_put(&asm_symmap, sym->name, sym);
  return sym;
}

void asm_define_label(const char *name) {
  AsmSymbol *sym = asm_get_symbol(name);
  if (sym->defined)
    asm_error("symbol '%s' is already defined", name);
  sym->defined = true;
  sym->sect = asm_cur_sect;
  sym->value = asm_cur_sect->size;
}

// 数字のローカルラベル（1: と 1b、1f）
TLS int numlabel_count[10];
