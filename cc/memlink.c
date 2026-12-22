// メモリ上のリンカの全体の流れ: 大きさを数え、置いて、名前の番地を決める（中の構成は memlink_int.h）

#include "memlink_int.h"

void __clear_cache(void *begin, void *end);

TLS static int64_t tls_base_next = -1;   // slimcc_link_tls_base（次の 1 回だけ）

void slimcc_link_tls_base(long long base) {
  tls_base_next = base;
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

// ふつうのセクションの位置を決める
static void place_sections(MemLink *l) {
  l->tls_align = 1;
  for (int k = 0; k < l->nobj; k++) {
    AsmObj *obj = l->objs[k];
    l->sect_ofs[k] = calloc(obj->nsect ? obj->nsect : 1, sizeof(int64_t));
    l->tls_pos[k] = calloc(obj->nsect ? obj->nsect : 1, sizeof(int64_t));
    for (int i = 0; i < obj->nsect; i++) {
      AsmSection *sec = obj->sects[i];
      if (!is_placed(sec))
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

// 中継コードと GOT の場所を、いちばん多いときの数だけ取る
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
  l->got_base = l->size;
  l->size += (int64_t)l->ngot * 8;
}

static void copy_sections(MemLink *l) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++) {
      AsmSection *sec = l->objs[k]->sects[i];
      if (is_placed(sec) && sec->type != ASM_SHT_NOBITS)
        memcpy(l->mem + l->sect_ofs[k][i], sec->data, sec->size);
    }
}

// k 番目のオブジェクトのシンボル s の番地を決めて、表に入れる
static void define_symbol(MemLink *l, int k, AsmSymbol *s) {
  if (s->is_common) {
    if (!hashmap_get(&l->gdef, s->name))
      hashmap_put(&l->img->syms, strdup(s->name), l->mem + get_num(&l->common, s->name) - 1);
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
  void *addr = s->sect ? l->mem + l->sect_ofs[k][s->sect->index] + s->value
                       : (void *)(intptr_t)s->value;   // 絶対値（.set NAME, 定数）
  if (local)
    hashmap_put(&l->locals[k], s->name, addr);
  else
    hashmap_put(&l->img->syms, strdup(s->name), addr);   // obj を先に解放してもよいように複製する
}

static void define_symbols(MemLink *l) {
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsect; i++)
      hashmap_put(&l->sect_addr[k], l->objs[k]->sects[i]->name, l->mem + l->sect_ofs[k][i]);
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->objs[k]->nsym; i++)
      define_symbol(l, k, l->objs[k]->syms[i]);

  // slimcc_symbol はローカルなシンボルも引ける（同じ名前のグローバルがなければ。前からの振る舞い）
  HashMap *syms = &l->img->syms;
  for (int k = 0; k < l->nobj; k++)
    for (int i = 0; i < l->locals[k].capacity; i++) {
      HashEntry *e = &l->locals[k].buckets[i];
      if (e->key && e->key != TOMBSTONE && !hashmap_get2(syms, e->key, e->keylen))
        hashmap_put2(syms, strndup(e->key, e->keylen), e->keylen, e->val);
    }
}

static SlimccImage *new_image(MemLink *l, SlimccFree *free_mem) {
  SlimccImage *img = calloc(1, sizeof(SlimccImage));
  img->mem = l->mem;
  img->size = l->size;
  img->free_mem = free_mem;
  if (l->any_tls && l->tls_base >= 0) {
    img->has_tls = true;
    img->tls_init = l->mem + l->tls_mem;
    img->tls_init_size = l->tls_init_size;
    img->tls_size = l->tls_size;
    img->tls_off = l->tls_off;
  }
  return img;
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
  l.sect_ofs = calloc(nobj, sizeof(int64_t *));
  l.tls_pos = calloc(nobj, sizeof(int64_t *));
  l.tls_locals = calloc(nobj, sizeof(HashMap));
  l.locals = calloc(nobj, sizeof(HashMap));
  l.sect_addr = calloc(nobj, sizeof(HashMap));

  // 1. 大きさを数える（セクション、コモンシンボル、中継コード、GOT）
  place_sections(&l);
  place_tls(&l);
  collect_globals(&l);
  place_commons(&l);
  place_stubs(&l);

  l.mem = alloc(l.size ? l.size : 1);
  if (!l.mem) {
    fprintf(stderr, "link error: out of memory (%" PRIi64 " bytes)\n", l.size);
    free_state(&l);
    return NULL;
  }
  memset(l.mem, 0, l.size);

  // 2. 中身を置き、シンボルの番地を決めて、リロケーションを解決する
  l.img = new_image(&l, free_mem);
  copy_sections(&l);
  define_symbols(&l);
  link_relocs(&l);
  link_lines(&l);
  link_debug_vars(&l);
  free_state(&l);

  if (l.failed) {
    slimcc_free_image(l.img);
    return NULL;
  }
  __clear_cache(l.mem, l.mem + l.size);   // 命令キャッシュとの整合を取る
  return l.img;
}

SlimccImage *slimcc_link(SlimccObj *sobj, SlimccResolver *resolve, void *ctx,
                         SlimccAlloc *alloc, SlimccFree *free_mem) {
  return slimcc_link_many(&sobj, 1, resolve, ctx, alloc, free_mem);
}
