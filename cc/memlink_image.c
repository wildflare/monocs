// メモリ上のリンカ: つないだ結果（SlimccImage）を調べる・捨てる、行の表

#include "memlink_int.h"

static int cmp_imgline(const void *a, const void *b) {
  const ImgLine *x = a, *y = b;
  if (x->addr != y->addr)
    return x->addr < y->addr ? -1 : 1;
  return (x->file != NULL) - (y->file != NULL);   // 同じ番地なら「わからない」（前のセクションの終わり）を先に
}

// オブジェクトの行の表を、置いた番地に直して img に写す（2026-12-03）
void link_lines(MemLink *l) {
  SlimccImage *img = l->img;
  AsmObj *const *objs = l->objs;
  int nobj = l->nobj;
  int n = 0;
  for (int k = 0; k < nobj; k++)
    for (int i = 0; i < objs[k]->nsect; i++)
      if (objs[k]->sects[i]->nline)
        n += objs[k]->sects[i]->nline + 1;
  if (!n)
    return;
  img->lines = link_keep_alloc(sizeof(ImgLine) * n);
  if (!img->lines)
    return;
  HashMap names = {0};
  bool sorted = true;
  for (int k = 0; k < nobj; k++) {
    AsmObj *o = objs[k];
    for (int i = 0; i < o->nsect; i++) {
      AsmSection *sec = o->sects[i];
      if (!sec->nline || !(sec->flags & ASM_SHF_ALLOC))
        continue;
      const uint8_t *base = link_at(l, l->sect_ofs[k][i]);
      for (int j = 0; j < sec->nline; j++) {
        AsmLine *ln = &sec->lines[j];
        const char *name = ln->file < (uint32_t)o->nlfile ? o->lfiles[ln->file] : NULL;
        if (name && ln->line) {
          char *kept = hashmap_get(&names, name);
          if (!kept) {
            kept = link_keep_alloc(strlen(name) + 1);
            if (!kept)
              continue;
            strcpy(kept, name);
            hashmap_put(&names, kept, kept);
            img->lfiles = realloc(img->lfiles, sizeof(char *) * (img->nlfiles + 1));
            img->lfiles[img->nlfiles++] = kept;
          }
          name = kept;
        } else {
          name = NULL;
        }
        ImgLine e = {base + ln->offset, name, name ? ln->line : 0};
        if (img->nlines && e.addr < img->lines[img->nlines - 1].addr)
          sorted = false;
        img->lines[img->nlines++] = e;
      }
      ImgLine end = {base + sec->size, NULL, 0};   // セクションの終わりから先はわからない
      if (img->nlines && end.addr < img->lines[img->nlines - 1].addr)
        sorted = false;
      img->lines[img->nlines++] = end;
    }
  }
  free(names.buckets);
  if (!sorted)
    qsort(img->lines, img->nlines, sizeof(ImgLine), cmp_imgline);
}

// .slimcc_vars（run -g の変数の表。cc/gen_debug.c の emit_var_table）の置き場所を覚える
void link_debug_vars(MemLink *l) {
  SlimccImage *img = l->img;
  AsmObj *const *objs = l->objs;
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < objs[k]->nsect; i++) {
      AsmSection *sec = objs[k]->sects[i];
      if (!sec->size || !(sec->flags & ASM_SHF_ALLOC) || strcmp(sec->name, ".slimcc_vars"))
        continue;
      img->dv_start = realloc(img->dv_start, sizeof(*img->dv_start) * (img->ndv + 1));
      img->dv_size = realloc(img->dv_size, sizeof(*img->dv_size) * (img->ndv + 1));
      img->dv_start[img->ndv] = link_at(l, l->sect_ofs[k][i]);
      img->dv_size[img->ndv++] = sec->size;
    }
}

bool slimcc_debug_vars(SlimccImage *img, int i, const void **data, size_t *size) {
  if (!img || i < 0 || i >= img->ndv)
    return false;
  *data = img->dv_start[i];
  *size = img->dv_size[i];
  return true;
}

// addr の命令のソースの位置。わからなければ false
bool slimcc_line_at(SlimccImage *img, const void *addr, const char **file, int *line) {
  const uint8_t *a = addr;
  if (!img || !img->nlines || a < img->lines[0].addr)
    return false;
  int lo = 0, hi = img->nlines - 1;     // a 以下でいちばん後ろの項目
  while (lo < hi) {
    int mid = (lo + hi + 1) / 2;
    if (img->lines[mid].addr <= a)
      lo = mid;
    else
      hi = mid - 1;
  }
  // 同じ番地に項目が続くとき（セクションの終わりと次の始め）は後ろのもの
  if (!img->lines[lo].file)
    return false;
  *file = img->lines[lo].file;
  *line = (int)img->lines[lo].line;
  return true;
}

// 行の表の i 番目（番地の順。file が NULL の項目は、そこから先の位置がわからない）。なければ false（run -d）
bool slimcc_line_entry(SlimccImage *img, int i, const void **addr, const char **file, int *line) {
  if (!img || i < 0 || i >= img->nlines)
    return false;
  *addr = img->lines[i].addr;
  *file = img->lines[i].file;
  *line = (int)img->lines[i].line;
  return true;
}

bool slimcc_image_tls(SlimccImage *img, const void **init, size_t *init_size, size_t *size, size_t *off) {
  if (!img->has_tls)
    return false;
  *init = img->tls_init;
  *init_size = img->tls_init_size;
  *size = img->tls_size;
  *off = img->tls_off;
  return true;
}

void *slimcc_symbol(SlimccImage *img, const char *name) {
  return hashmap_get(&img->syms, name);
}

static int cmp_sorted(const void *a, const void *b) {
  const SortedSym *x = a, *y = b;
  if (x->addr != y->addr)
    return x->addr < y->addr ? -1 : 1;
  return strcmp(x->name, y->name); // 同じ番地なら名前の順（結果をいつも同じにする）
}

// addr を含む（addr 以下でいちばん近い）シンボルの名前。addr が img の外なら NULL。off に addr との差
const char *slimcc_symbol_at(SlimccImage *img, const void *addr, size_t *off) {
  const uint8_t *a = addr;
  bool inside = false;
  for (int k = 0; k < SLIMCC_NAREA; k++)
    inside |= a >= img->area[k].mem && a < img->area[k].mem + img->area[k].size;
  if (!inside)
    return NULL;
  if (!img->sorted) {
    img->sorted = calloc(img->syms.used + 1, sizeof(SortedSym));
    if (!img->sorted)
      return NULL;
    for (int i = 0; i < img->syms.capacity; i++) {
      HashEntry *e = &img->syms.buckets[i];
      // .L で始まるもの（コンパイラが作る分岐先・定数のラベル）は関数ではないので除く
      if (e->key && e->key != TOMBSTONE && strncmp(e->key, ".L", 2))
        img->sorted[img->nsorted++] = (SortedSym){e->val, e->key};
    }
    qsort(img->sorted, img->nsorted, sizeof(SortedSym), cmp_sorted);
  }
  int lo = 0, hi = img->nsorted - 1, best = -1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    if (img->sorted[mid].addr <= a) {
      best = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  if (best < 0)
    return NULL;
  // 同じ番地の名前が並ぶときは、その最初（名前の順で先）
  while (best > 0 && img->sorted[best - 1].addr == img->sorted[best].addr)
    best--;
  if (off)
    *off = (size_t)(a - img->sorted[best].addr);
  return img->sorted[best].name;
}

void slimcc_image_range(SlimccImage *img, SlimccArea area, void **mem, size_t *size) {
  *mem = img->area[area].mem;
  *size = img->area[area].size;
}

void slimcc_free_image(SlimccImage *img) {
  if (!img)
    return;
  link_free_image_memory(img);
  for (int i = 0; i < img->syms.capacity; i++)
    if (!img->names && img->syms.buckets[i].key && img->syms.buckets[i].key != TOMBSTONE)
      free((void *)img->syms.buckets[i].key);
  free(img->names);
  free(img->syms.buckets);
  free(img->sorted);
  free(img->lines);
  for (int i = 0; i < img->nlfiles; i++)
    free(img->lfiles[i]);
  free(img->lfiles);
  free(img->dv_start);
  free(img->dv_size);
  free(img);
}
