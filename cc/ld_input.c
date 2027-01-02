// リンカ: .o と .a を読む

#include "ld_int.h"

static LdSym *intern(const char *name) {
  LdSym *s = map_get(&symtab, name);
  if (s)
    return s;
  s = ld_calloc(1, sizeof(LdSym));
  s->name = ld_strdup(name);
  s->got = -1;
  map_put(&symtab, s->name, s);
  if (nsyms == capsyms)
    GROW(all_syms, capsyms);
  all_syms[nsyms++] = s;
  return s;
}

// ELF の .o を読み、シンボルを登録する（buf は呼び出し側が確保し、所有権を移す）
void add_object(char *name, uint8_t *buf, size_t len) {
  InObj *o = ld_calloc(1, sizeof(InObj));
  o->name = name;
  o->buf = buf;
  o->len = len;

  if (len < 64 || memcmp(buf, "\x7f" "ELF", 4) || buf[4] != 2 || buf[5] != 1)
    ld_error("%s: not a 64-bit little-endian ELF file", name);
  if (rd(buf + 16, 2) != 1)
    ld_error("%s: not a relocatable file", name);
  if (rd(buf + 18, 2) != ELF_MACHINE)
    ld_error("%s: not an " ELF_MACHINE_NAME " file", name);

  uint64_t shoff = rd(buf + 0x28, 8);
  int shentsize = rd(buf + 0x3A, 2);
  int shnum = rd(buf + 0x3C, 2);
  int shstrndx = rd(buf + 0x3E, 2);
  if (shoff + (uint64_t)shnum * shentsize > len || shentsize < 64)
    ld_error("%s: bad section header table", name);

  o->nsect = shnum;
  o->sects = ld_calloc(shnum, sizeof(InSection));
  const uint8_t *sh_strs = buf + rd(buf + shoff + shstrndx * shentsize + 0x18, 8);
  for (int i = 0; i < shnum; i++) {
    const uint8_t *h = buf + shoff + i * shentsize;
    InSection *s = &o->sects[i];
    s->obj = o;
    s->idx = i;
    s->name = (const char *)sh_strs + rd(h, 4);
    s->type = rd(h + 4, 4);
    s->flags = rd(h + 8, 8);
    uint64_t off = rd(h + 0x18, 8);
    s->size = rd(h + 0x20, 8);
    s->align = rd(h + 0x30, 8);
    if (s->align == 0)
      s->align = 1;
    if (s->type != SHT_NOBITS && off + s->size > len)
      ld_error("%s: section %s is out of the file", name, s->name);
    s->data = buf + off;
    if (s->type == SHT_SYMTAB) {
      o->symtab = s->data;
      o->nsym = s->size / 24;
      o->first_global = rd(h + 0x2C, 4); // sh_info
      int link = rd(h + 0x28, 4);
      o->strtab = (const char *)buf + rd(buf + shoff + link * shentsize + 0x18, 8);
    }
  }
  // リロケーションのセクションを、対象のセクションに結びつける
  for (int i = 0; i < shnum; i++) {
    const uint8_t *h = buf + shoff + i * shentsize;
    if (o->sects[i].type == SHT_RELA) {
      int target = rd(h + 0x2C, 4);
      if (target <= 0 || target >= shnum)
        ld_error("%s: bad relocation section", name);
      o->sects[target].rela_idx = i;
    }
  }

  // シンボル
  o->gsyms = ld_calloc(o->nsym, sizeof(LdSym *));
  o->local_got = ld_calloc(o->nsym, sizeof(int));
  for (int i = 0; i < o->nsym; i++)
    o->local_got[i] = -1;
  for (int i = o->first_global; i < o->nsym; i++) {
    ElfSym es = get_sym(o, i);
    int bind = es.info >> 4;
    const char *sname = o->strtab + es.name;
    if (bind != STB_GLOBAL && bind != STB_WEAK)
      ld_error("%s: bad symbol binding of %s", name, sname);
    if (es.shndx == SHN_COMMON)
      ld_error("%s: common symbol %s is not supported (use -fno-common)", name, sname);
    LdSym *s = intern(sname);
    o->gsyms[i] = s;
    if (es.shndx == SHN_UNDEF) {
      if (bind == STB_GLOBAL)
        s->strong_ref = true;
      continue;
    }
    bool weak = bind == STB_WEAK;
    if (s->defined) {
      if (weak || s->weak_def == false) {
        if (!weak && !s->weak_def)
          ld_error("multiple definition of '%s' (%s and %s)", sname, s->obj->name, name);
        continue;
      }
    }
    s->defined = true;
    s->weak_def = weak;
    s->obj = o;
    s->shndx = es.shndx;
    s->value = es.value;
  }

  if (nobj == capobj)
    GROW(objs, capobj);
  objs[nobj++] = o;
  if (ld_verbose)
    fprintf(stderr, "slimld: loaded %s\n", name);
}

uint8_t *read_file(const char *path, size_t *len) {
  FILE *fp = fopen(path, "rb");
  if (!fp)
    ld_error("%s: cannot open: %s", path, strerror(errno));
  size_t cap = 1 << 16, n = 0;
  uint8_t *buf = malloc(cap);
  for (;;) {
    if (!buf)
      ld_error("out of memory");
    size_t r = fread(buf + n, 1, cap - n, fp);
    n += r;
    if (n < cap)
      break;
    buf = realloc(buf, cap *= 2);
  }
  fclose(fp);
  *len = n;
  return ld_track(buf);
}

//
// .a（ar 形式。GNU のシンボル索引 "/" と長い名前の表 "//"）
//

static uint64_t ar_dec(const uint8_t *p, int n) {
  uint64_t v = 0;
  for (int i = 0; i < n && p[i] >= '0' && p[i] <= '9'; i++)
    v = v * 10 + (p[i] - '0');
  return v;
}

Archive *open_archive(const char *path, uint8_t *buf, size_t len) {
  Archive *ar = ld_calloc(1, sizeof(Archive));
  ar->path = ld_strdup(path);
  ar->buf = buf;
  ar->len = len;
  bool have_index = false;
  for (uint64_t ofs = 8; ofs + 60 <= len;) {
    const uint8_t *h = buf + ofs;
    uint64_t size = ar_dec(h + 48, 10);
    const uint8_t *data = h + 60;
    if (ofs + 60 + size > len)
      ld_error("%s: broken archive", path);
    if (!memcmp(h, "/               ", 16) || !memcmp(h, "/SYM64/         ", 16)) {
      int w = h[1] == 'S' ? 8 : 4;
      // 個数とメンバーの位置は大きい方を先に置く（ビッグエンディアン）
      uint64_t n = 0;
      for (int i = 0; i < w; i++)
        n = (n << 8) | data[i];
      ar->nsym = n;
      ar->sym_names = ld_calloc(n, sizeof(char *));
      ar->sym_member = ld_calloc(n, sizeof(uint64_t));
      const char *names = (const char *)data + w + n * w;
      for (uint64_t i = 0; i < n; i++) {
        uint64_t m = 0;
        for (int j = 0; j < w; j++)
          m = (m << 8) | data[w + i * w + j];
        ar->sym_member[i] = m;
        ar->sym_names[i] = names;
        names += strlen(names) + 1;
      }
      have_index = true;
    } else if (!memcmp(h, "//              ", 16)) {
      ar->longnames = (const char *)data;
      ar->longnames_len = size;
    }
    ofs += 60 + size + (size & 1);
  }
  if (!have_index)
    ld_error("%s: archive has no symbol index (run ranlib)", path);
  return ar;
}

static char *member_name(Archive *ar, const uint8_t *h) {
  char name[17];
  if (h[0] == '/' && h[1] >= '0' && h[1] <= '9') {
    uint64_t ofs = ar_dec(h + 1, 15);
    if (!ar->longnames || ofs >= ar->longnames_len)
      ld_error("%s: bad long member name", ar->path);
    const char *p = ar->longnames + ofs;
    const char *e = p;
    while (e < ar->longnames + ar->longnames_len && *e != '/' && *e != '\n')
      e++;
    return ld_format("%s(%.*s)", ar->path, (int)(e - p), p);
  }
  memcpy(name, h, 16);
  name[16] = '\0';
  for (int i = 0; i < 16; i++)
    if (name[i] == '/' || name[i] == ' ') {
      name[i] = '\0';
      break;
    }
  return ld_format("%s(%s)", ar->path, name);
}

static void load_member(Archive *ar, uint64_t ofs) {
  if (ofs + 60 > ar->len)
    ld_error("%s: bad member offset", ar->path);
  const uint8_t *h = ar->buf + ofs;
  uint64_t size = ar_dec(h + 48, 10);
  if (ofs + 60 + size > ar->len)
    ld_error("%s: broken archive", ar->path);
  // ELF の構造を整列した位置で読めるよう、コピーする
  uint8_t *buf = ld_track(malloc(size ? size : 1));
  memcpy(buf, h + 60, size);
  add_object(member_name(ar, h), buf, size);
}

// 未定義のシンボルを定義するメンバーを読み込む。読み込んだら true
bool scan_archive(Archive *ar) {
  bool any = false;
  for (bool again = true; again;) {
    again = false;
    for (int i = 0; i < ar->nsym; i++) {
      char key[32];
      snprintf(key, sizeof(key), "%llu", (unsigned long long)ar->sym_member[i]);
      if (map_get(&ar->loaded, key))
        continue;
      LdSym *s = map_get(&symtab, ar->sym_names[i]);
      if (!s || s->defined || !s->strong_ref)
        continue;
      map_put(&ar->loaded, ld_strdup(key), (void *)1);
      load_member(ar, ar->sym_member[i]);
      again = any = true;
    }
  }
  return any;
}

TLS OutSection *outs[64];
TLS int nout;
