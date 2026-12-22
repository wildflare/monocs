// slimld: Monocs のカーネル用の静的リンカの、全体の流れと出力（API は ld.h、中の構成は ld_int.h）

#include "ld_int.h"

//
// 出力
//
static void write_output(const SlimldOptions *opt) {
  // 中身を作る
  uint64_t end = LOAD_ADDR;
  for (int i = 0; i < nout; i++) {
    OutSection *o = outs[i];
    if (o->type == SHT_PROGBITS) {
      o->data = ld_calloc(1, o->size);
      if (o->size)
        end = MAX(end, o->addr + o->size);
    }
  }
  for (int i = 0; i < nobj; i++)
    for (int j = 1; j < objs[i]->nsect; j++) {
      InSection *s = &objs[i]->sects[j];
      if (s->placed && s->type == SHT_PROGBITS)
        memcpy(s->out->data + (s->addr - s->out->addr), s->data, s->size);
    }
  for (int i = 0; i < ngot; i++) {
    bool weak;
    uint64_t v = gots[i].gsym ? ldsym_addr(gots[i].gsym) : sym_addr(gots[i].obj, gots[i].sym, &weak);
    if (gots[i].gsym && !gots[i].gsym->defined && gots[i].gsym->strong_ref)
      ld_error("undefined reference to '%s'", gots[i].gsym->name);
    wr(got_out->data + 8 * (1 + i), v, 8);
  }
  for (int i = 0; i < nobj; i++)
    for (int j = 1; j < objs[i]->nsect; j++) {
      InSection *s = &objs[i]->sects[j];
      if (s->placed && s->rela_idx && s->type == SHT_PROGBITS)
        relocate_section(s);
    }

  // イメージ（objcopy -O binary と同じく、読み込み先から最後の PROGBITS の終わりまで）
  uint8_t *img = ld_calloc(1, end - LOAD_ADDR);
  for (int i = 0; i < nout; i++) {
    OutSection *o = outs[i];
    if (o->type == SHT_PROGBITS && o->size)
      memcpy(img + (o->addr - LOAD_ADDR), o->data, o->size);
  }
  FILE *fp = fopen(opt->output, "wb");
  if (!fp)
    ld_error("%s: cannot open: %s", opt->output, strerror(errno));
  if (fwrite(img, 1, end - LOAD_ADDR, fp) != end - LOAD_ADDR || fclose(fp))
    ld_error("%s: write error", opt->output);

  if (opt->map) {
    fp = fopen(opt->map, "w");
    if (!fp)
      ld_error("%s: cannot open: %s", opt->map, strerror(errno));
    for (int i = 0; i < nout; i++)
      fprintf(fp, "section %016llx %08llx %s\n", (unsigned long long)outs[i]->addr,
              (unsigned long long)outs[i]->size, outs[i]->name);
    for (int i = 0; i < nsyms; i++) {
      LdSym *s = all_syms[i];
      if (s->defined)
        fprintf(fp, "%016llx %s\n", (unsigned long long)ldsym_addr(s), s->name);
    }
    // ファイルの中だけの関数（static）も（perf record の関数名。tools/perf/mksym.py）
    for (int k = 0; k < nobj; k++) {
      InObj *o = objs[k];
      for (int i = 1; i < o->first_global; i++) {
        ElfSym es = get_sym(o, i);
        if ((es.info & 0xF) != STT_FUNC || es.shndx == 0 || es.shndx >= o->nsect || !o->sects[es.shndx].placed)
          continue;
        fprintf(fp, "%016llx %s\n", (unsigned long long)(o->sects[es.shndx].addr + es.value),
                o->strtab + es.name);
      }
    }
    fclose(fp);
  }
}

static void reset(void) {
  free(objs);
  objs = NULL;
  nobj = capobj = 0;
  map_free(&symtab);
  free(all_syms);
  all_syms = NULL;
  nsyms = capsyms = 0;
  free(gots);
  gots = NULL;
  ngot = capgot = 0;
  nout = 0;
  got_out = gotplt_out = NULL;
}

TLS static Archive *ars[64];
TLS static int nar;

int slimld_link(const SlimldOptions *opt) {
  ld_verbose = opt->verbose;
  nar = 0;

  if (setjmp(ld_error_jb)) {
    for (int i = 0; i < nar; i++) {
      map_free(&ars[i]->loaded);
    }
    reset();
    ld_free_all();
    return 1;
  }

  for (const char *const *p = opt->inputs; *p; p++) {
    size_t len;
    uint8_t *buf = read_file(*p, &len);
    if (len >= 8 && !memcmp(buf, "!<arch>\n", 8)) {
      if (nar == (int)(sizeof(ars) / sizeof(*ars)))
        ld_error("too many archives");
      ars[nar++] = open_archive(*p, buf, len);
    } else {
      add_object(ld_strdup(*p), buf, len);
    }
  }
  // .a はまとめて 1 つのグループ（--start-group ... --end-group）
  for (bool again = true; again;) {
    again = false;
    for (int i = 0; i < nar; i++)
      if (scan_archive(ars[i]))
        again = true;
  }

  layout();
  for (int i = 0; i < nsyms; i++)
    if (!all_syms[i]->defined && all_syms[i]->strong_ref)
      ld_error("undefined reference to '%s'", all_syms[i]->name);

  write_output(opt);

  for (int i = 0; i < nar; i++)
    map_free(&ars[i]->loaded);
  reset();
  ld_free_all();
  return 0;
}
