// メモリ上のリンカの全体の流れ: 大きさを数え、置いて、名前の番地を決める（中の構成は memlink_int.h）

#include "memlink_int.h"

void __clear_cache(void *begin, void *end);

TLS static int64_t tls_base_next = -1;   // slimcc_link_tls_base（次の 1 回だけ）

void slimcc_link_tls_base(long long base) {
  tls_base_next = base;
}

TLS static SlimccAreaAlloc *area_alloc_next; // slimcc_link_areas（次の 1 回だけ）
TLS static SlimccAreaFree *area_free_next;

void slimcc_link_areas(SlimccAreaAlloc *alloc, SlimccAreaFree *free_area) {
  area_alloc_next = alloc;
  area_free_next = free_area;
}

void link_error(MemLink *l, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "link error: ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
  l->failed = true;
}

static void free_keys(HashMap *map) {
  for (int i = 0; i < map->capacity; i++)
    if (map->buckets[i].key && map->buckets[i].key != TOMBSTONE)
      free((void *)map->buckets[i].key);
  free(map->buckets);
  *map = (HashMap){0};
}

// 置くセクションか（大きさがあり、SHF_ALLOC）
static bool is_placed(const AsmSection *sec) {
  return (sec->flags & ASM_SHF_ALLOC) && sec->size;
}

static SlimccArea area_of(const AsmSection *sec) {
  if (sec->flags & ASM_SHF_EXECINSTR)
    return SLIMCC_CODE;
  // .data.rel.ro: 番地を含む const の変数（つないだ後は書き換えない）
  if (!(sec->flags & (ASM_SHF_WRITE | ASM_SHF_TLS)) || !strncmp(sec->name, ".data.rel.ro", 12))
    return SLIMCC_CONST;
  return SLIMCC_DATA;
}

// 場所 area に置く、ふつうのセクションの位置を決める
static void place_sections(MemLink *l, SlimccArea area) {
  for (int k = 0; k < l->nobj; k++) {
    AsmObj *obj = l->objs[k];
    for (int i = 0; i < obj->nsect; i++) {
      AsmSection *sec = obj->sects[i];
      if (!is_placed(sec) || area_of(sec) != area)
        continue;
      if (sec->flags & ASM_SHF_TLS) {
        if (l->tls_base < 0)
          link_error(l, "thread-local variables are not supported here");
        l->any_tls = true;
        l->tls_align = MAX(l->tls_align, MAX(sec->align, 1));
        continue;
      }
      l->size = align_to(l->size, MAX(sec->align, 1));
      l->sect_ofs[k][i] = l->size;
      l->size += sec->size;
    }
  }
}

// TLS のセクションのうち、.tdata の仲間（nobits が偽）か .tbss の仲間を pos から並べる。返すのは終わりの位置
static int64_t place_tls_kind(MemLink *l, int64_t pos, bool nobits) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++) {
      AsmSection *sec = l->objs[k]->sects[i];
      if (!is_placed(sec) || !(sec->flags & ASM_SHF_TLS) || (sec->type == ASM_SHT_NOBITS) != nobits)
        continue;
      pos = align_to(pos, MAX(sec->align, 1));
      l->tls_pos[k][i] = pos;
      l->sect_ofs[k][i] = l->tls_mem + pos;
      pos += sec->size;
    }
  return pos;
}

// TLS: .tdata（初期値のあるもの）を先に、.tbss を後に。.tdata はひな形として配置したメモリに置く
static void place_tls(MemLink *l) {
  if (!l->any_tls || l->tls_base < 0)
    return;
  if (l->tls_align > 64)
    link_error(l, "thread-local variables aligned to more than 64 bytes are not supported");
  l->tls_off = align_to(l->tls_base, MAX(l->tls_align, 16));
  l->size = align_to(l->size, l->tls_align);
  l->tls_mem = l->size;
  l->tls_init_size = place_tls_kind(l, 0, false);
  l->tls_size = place_tls_kind(l, l->tls_init_size, true);
  l->size += l->tls_init_size;
}

// グローバルな定義（コモン以外）を集める。強い定義が 2 つあれば誤り、弱い定義は強い定義に負ける
static void collect_globals(MemLink *l) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsym; i++) {
      AsmSymbol *s = l->objs[k]->syms[i];
      if (!s->defined || s->is_common || s->bind == ASM_STB_LOCAL)
        continue;
      AsmSymbol *prev = hashmap_get(&l->gdef, s->name);
      if (prev && prev->bind != ASM_STB_WEAK && s->bind != ASM_STB_WEAK) {
        link_error(l, "multiple definition of '%s'", s->name);
        continue;
      }
      if (prev && s->bind == ASM_STB_WEAK)
        continue;
      hashmap_put(&l->gdef, s->name, s);
    }
}

static int64_t get_num(HashMap *map, const char *key) {
  return (int64_t)(intptr_t)hashmap_get(map, key);
}

static void put_num(HashMap *map, const char *key, int64_t val) {
  hashmap_put(map, key, (void *)(intptr_t)val);
}

// コモンシンボル: 定義がなければ、同じ名前で 1 つ（大きさと境界は最大のもの）
static void place_commons(MemLink *l) {
  HashMap csize = {0}, calign = {0};
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsym; i++) {
      AsmSymbol *s = l->objs[k]->syms[i];
      if (!s->is_common || hashmap_get(&l->gdef, s->name))
        continue;
      put_num(&csize, s->name, MAX(get_num(&csize, s->name), s->size));
      put_num(&calign, s->name, MAX(get_num(&calign, s->name), MAX(s->common_align, 1)));
    }
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsym; i++) {
      AsmSymbol *s = l->objs[k]->syms[i];
      if (!s->is_common || hashmap_get(&l->gdef, s->name) || hashmap_get(&l->common, s->name))
        continue;
      l->size = align_to(l->size, get_num(&calign, s->name));
      put_num(&l->common, s->name, l->size + 1);
      l->size += get_num(&csize, s->name);
    }
  free(csize.buckets);
  free(calign.buckets);
}

// 中継コードの場所を、いちばん多いときの数だけ取り、GOT の項目の数も数える
static void place_stubs(MemLink *l) {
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

static void place_got(MemLink *l) {
  l->size = align_to(l->size, 16);
  l->got_base = l->size;
  l->size += (int64_t)l->ngot * 8;
}

// 場所 area を終える（機械語・定数は、次の場所と同じページに入らないように）
static void end_area(MemLink *l, SlimccArea area) {
  if (area != SLIMCC_DATA)
    l->size = align_to(l->size, 4096);
  l->end[area] = l->size;
}

void link_free_image_memory(SlimccImage *img) {
  if (img->free_area) {
    for (int a = 0; a < SLIMCC_NAREA; a++)
      if (img->area[a].mem)
        img->free_area(img->area[a].mem, img->area[a].size, a);
  } else if (img->free_mem && img->whole) {
    img->free_mem(img->whole, img->whole_size);
  }
}

// 数えた大きさのメモリを取り、0 にする。取れなければ NULL
static SlimccImage *alloc_image(MemLink *l, SlimccAlloc *alloc, SlimccFree *free_mem, SlimccAreaAlloc *area_alloc,
                                SlimccAreaFree *free_area) {
  SlimccImage *img = link_keep_alloc(sizeof(SlimccImage));
  if (!img)
    return NULL;
  *img = (SlimccImage){0};
  img->free_mem = free_mem;
  img->free_area = area_alloc ? free_area : NULL;
  img->whole_size = l->size + 1;
  if (!area_alloc)
    img->whole = alloc(img->whole_size);
  bool ok = area_alloc || img->whole;
  for (int a = 0; a < SLIMCC_NAREA && ok; a++) {
    int64_t from = a ? l->end[a - 1] : 0;
    size_t size = l->end[a] - from;
    if (a == SLIMCC_DATA && !size)
      size = 1;      // データの場所はいつもある（大きさのない変数の番地になる）
    img->area[a].size = size;
    if (size)
      img->area[a].mem = area_alloc ? area_alloc(size, a) : img->whole + from;
    ok = !size || img->area[a].mem;
    if (size && ok)
      memset(img->area[a].mem, 0, size);
  }
  if (ok)
    return img;
  if (!area_alloc)  // 確保の関数をもらったときは、渡した側が知らせる（場所を空けて、やり直すことがある）
    fprintf(stderr, "link error: out of memory (%" PRIi64 " bytes)\n", l->size);
  link_free_image_memory(img);
  free(img);
  return NULL;
}

static void copy_sections(MemLink *l) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++) {
      AsmSection *sec = l->objs[k]->sects[i];
      if (is_placed(sec) && sec->type != ASM_SHT_NOBITS)
        memcpy(link_at(l, l->sect_ofs[k][i]), sec->data, sec->size);
    }
}

// k 番目のオブジェクトのシンボル s の番地を決めて、表に入れる
static void define_symbol(MemLink *l, int k, AsmSymbol *s) {
  if (s->is_common) {
    if (!hashmap_get(&l->gdef, s->name))
      hashmap_put(&l->img->syms, strdup(s->name), link_at(l, get_num(&l->common, s->name) - 1));
    return;
  }
  if (!s->defined)
    return;
  bool local = s->bind == ASM_STB_LOCAL;
  if (!local && hashmap_get(&l->gdef, s->name) != s)
    return;   // 別の定義が選ばれた

  if (s->sect && (s->sect->flags & ASM_SHF_TLS)) {
    if (l->tls_base >= 0)
      put_num(local ? &l->tls_locals[k] : &l->tls_syms, s->name,
              l->tls_off + l->tls_pos[k][s->sect->index] + s->value);
    return;
  }
  void *addr = s->sect ? link_at(l, l->sect_ofs[k][s->sect->index]) + s->value
                       : (void *)(intptr_t)s->value;   // 絶対値（.set NAME, 定数）
  if (local)
    hashmap_put(&l->locals[k], s->name, addr);
  else
    hashmap_put(&l->img->syms, strdup(s->name), addr);   // obj を先に解放してもよいように複製する
}

static void define_symbols(MemLink *l) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++)
      hashmap_put(&l->sect_addr[k], l->objs[k]->sects[i]->name, link_at(l, l->sect_ofs[k][i]));
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsym; i++)
      define_symbol(l, k, l->objs[k]->syms[i]);

  // slimcc_symbol はローカルなシンボルも引ける（同じ名前のグローバルがなければ。前からの振る舞い）
  HashMap *syms = &l->img->syms;
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->locals[k].capacity; i++) {
      HashEntry *e = &l->locals[k].buckets[i];
      // .L（コンパイラの作るラベル）は、つないだ後はだれも引かない（slimcc_symbol_at も除く）
      if (e->key && e->key != TOMBSTONE && strncmp(e->key, ".L", 2) && !hashmap_get2(syms, e->key, e->keylen))
        hashmap_put2(syms, strndup(e->key, e->keylen), e->keylen, e->val);
    }
}

void *link_keep_alloc(size_t size) {
  return slimcc_keep_alloc ? slimcc_keep_alloc(size) : malloc(size);
}

// 作っている間に伸ばした表を、残す場所に移す（取れなければ、そのまま）
static void *keep(void *p, size_t size) {
  void *q = p ? link_keep_alloc(size) : NULL;
  if (!q)
    return p;
  memcpy(q, p, size);
  free(p);
  return q;
}

static void keep_tables(SlimccImage *img) {
  img->syms.buckets = keep(img->syms.buckets, img->syms.capacity * sizeof(HashEntry));
  img->lfiles = keep(img->lfiles, img->nlfiles * sizeof(*img->lfiles));
  img->dv_start = keep(img->dv_start, img->ndv * sizeof(*img->dv_start));
  img->dv_size = keep(img->dv_size, img->ndv * sizeof(*img->dv_size));
}

// 名前を 1 つの塊にまとめる（プログラムが動いている間ずっと持つので、小さなものを散らばらせない。2026-12-27）
static void pool_names(SlimccImage *img) {
  size_t total = 0;
  for (int i = 0; i < img->syms.capacity; i++) {
    HashEntry *e = &img->syms.buckets[i];
    if (e->key && e->key != TOMBSTONE)
      total += e->keylen + 1;
  }
  char *p = img->names = link_keep_alloc(total + 1);
  if (!p)
    return;
  for (int i = 0; i < img->syms.capacity; i++) {
    HashEntry *e = &img->syms.buckets[i];
    if (!e->key || e->key == TOMBSTONE)
      continue;
    memcpy(p, e->key, e->keylen);
    p[e->keylen] = '\0';
    free((void *)e->key);
    e->key = p;
    p += e->keylen + 1;
  }
}

static void set_image_tls(MemLink *l) {
  SlimccImage *img = l->img;
  if (l->any_tls && l->tls_base >= 0) {
    img->has_tls = true;
    img->tls_init = link_at(l, l->tls_mem);
    img->tls_init_size = l->tls_init_size;
    img->tls_size = l->tls_size;
    img->tls_off = l->tls_off;
  }
}

static void free_state(MemLink *l) {
  for (int k = 0; k < l->nobj; k++) {
    free(l->sect_addr[k].buckets);
    free(l->locals[k].buckets);
    free(l->tls_locals[k].buckets);
    free(l->sect_ofs[k]);
    free(l->tls_pos[k]);
  }
  free(l->sect_addr);
  free(l->locals);
  free(l->tls_locals);
  free(l->sect_ofs);
  free(l->tls_pos);
  free(l->tls_syms.buckets);
  free(l->gdef.buckets);
  free(l->common.buckets);
  free_keys(&l->stubs);
  free_keys(&l->got);
}

// 複数のオブジェクトを 1 つのメモリに並べてつなぐ（GNU ld と同じく、STB_LOCAL のシンボルはそのオブジェクトの中だけ、
// グローバルなシンボルは全体で 1 つ。強い定義が 2 つあればエラー、弱い定義は強い定義に負ける。
// コモンシンボルは同じ名前で 1 つにまとめ、定義があれば定義を使う）
SlimccImage *slimcc_link_many(SlimccObj *const *sobjs, int nobj, SlimccResolver *resolve, void *ctx,
                              SlimccAlloc *alloc, SlimccFree *free_mem) {
  MemLink l = {.objs = (AsmObj *const *)sobjs, .nobj = nobj, .resolve = resolve, .ctx = ctx,
               .tls_base = tls_base_next};
  tls_base_next = -1;
  SlimccAreaAlloc *area_alloc = area_alloc_next;
  SlimccAreaFree *free_area = area_free_next;
  area_alloc_next = NULL;
  area_free_next = NULL;
  l.sect_ofs = calloc(nobj, sizeof(int64_t *));
  l.tls_pos = calloc(nobj, sizeof(int64_t *));
  l.tls_locals = calloc(nobj, sizeof(HashMap));
  l.locals = calloc(nobj, sizeof(HashMap));
  l.sect_addr = calloc(nobj, sizeof(HashMap));

  for (int k = 0; k < nobj; k++) {
    l.sect_ofs[k] = calloc(MAX(l.objs[k]->nsect, 1), sizeof(int64_t));
    l.tls_pos[k] = calloc(MAX(l.objs[k]->nsect, 1), sizeof(int64_t));
  }

  // 1. 大きさを数える: 機械語（セクション、中継コード）、定数（セクション、GOT）、データ（セクション、コモンシンボル）
  l.tls_align = 1;
  place_sections(&l, SLIMCC_CODE);
  place_stubs(&l);
  end_area(&l, SLIMCC_CODE);
  place_sections(&l, SLIMCC_CONST);
  place_got(&l);
  end_area(&l, SLIMCC_CONST);
  place_sections(&l, SLIMCC_DATA);
  place_tls(&l);
  collect_globals(&l);
  place_commons(&l);
  end_area(&l, SLIMCC_DATA);

  l.img = alloc_image(&l, alloc, free_mem, area_alloc, free_area);
  if (!l.img) {
    free_state(&l);
    return NULL;
  }

  // 2. 中身を置き、シンボルの番地を決めて、リロケーションを解決する
  set_image_tls(&l);
  copy_sections(&l);
  define_symbols(&l);
  link_relocs(&l);
  link_lines(&l);
  link_debug_vars(&l);
  free_state(&l);
  pool_names(l.img);
  keep_tables(l.img);

  if (l.failed) {
    slimcc_free_image(l.img);
    return NULL;
  }
  uint8_t *code = l.img->area[SLIMCC_CODE].mem;
  if (code)
    __clear_cache(code, code + l.end[SLIMCC_CODE]);   // 命令キャッシュとの整合を取る
  return l.img;
}

SlimccImage *slimcc_link(SlimccObj *sobj, SlimccResolver *resolve, void *ctx,
                         SlimccAlloc *alloc, SlimccFree *free_mem) {
  return slimcc_link_many(&sobj, 1, resolve, ctx, alloc, free_mem);
}
