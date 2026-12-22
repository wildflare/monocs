// 内蔵アセンブラ: アセンブラ指示（.section・.quad など）

#include "asm_int.h"

static void switch_section(AsmSection *sec) {
  if (sec != asm_cur_sect)
    asm_prev_sect = asm_cur_sect;
  asm_cur_sect = sec;
}

// "a" "b" などをつないだセクション名（.text."foo" など）を読む
static char *read_section_name(const char **rest, const char *p) {
  p = skip_space(p);
  char buf[1024];
  int len = 0;
  while (*p && *p != ',' && *p != ' ' && *p != '\t') {
    if (*p == '"') {
      p++;
      while (*p && *p != '"' && len < (int)sizeof(buf) - 1)
        buf[len++] = *p++;
      if (*p == '"')
        p++;
      continue;
    }
    if (len < (int)sizeof(buf) - 1)
      buf[len++] = *p;
    p++;
  }
  buf[len] = '\0';
  if (!len)
    asm_error("missing section name");
  *rest = p;
  return tmp_strdup(buf);
}

static void dir_section(const char *args) {
  const char *p;
  char *name = read_section_name(&p, args);
  bool is_new = !asm_find_section(name);
  AsmSection *sec = asm_get_section(name);
  char *ops[MAX_OPS];
  char *rest = tmp_strdup(skip_space(p));
  int n = 0;
  if (*rest == ',')
    n = split_operands(rest + 1, ops);
  if (n >= 1) {
    const char *f = skip_space(ops[0]);
    if (*f != '"')
      asm_error("bad section flags: '%s'", f);
    uint64_t flags = 0;
    for (f++; *f && *f != '"'; f++) {
      switch (*f) {
      case 'a': flags |= ASM_SHF_ALLOC; break;
      case 'w': flags |= ASM_SHF_WRITE; break;
      case 'x': flags |= ASM_SHF_EXECINSTR; break;
      case 'M': flags |= ASM_SHF_MERGE; break;
      case 'S': flags |= ASM_SHF_STRINGS; break;
      case 'T': flags |= ASM_SHF_TLS; break;
      case 'G': flags |= ASM_SHF_GROUP; break;
      default:  asm_error("unknown section flag '%c'", *f);
      }
    }
    if (is_new || flags)
      sec->flags = flags;
    if (is_new && (flags & ASM_SHF_EXECINSTR))
      sec->align = MAX(sec->align, 4);
  }
  if (n >= 2) {
    const char *t = skip_space(ops[1]);
    if (*t == '@' || *t == '%')
      t++;
    if (!strcmp(t, "progbits"))
      sec->type = ASM_SHT_PROGBITS;
    else if (!strcmp(t, "nobits"))
      sec->type = ASM_SHT_NOBITS;
    else if (!strcmp(t, "note"))
      sec->type = ASM_SHT_NOTE;
    else if (!strcmp(t, "init_array"))
      sec->type = ASM_SHT_INIT_ARRAY;
    else if (!strcmp(t, "fini_array"))
      sec->type = ASM_SHT_FINI_ARRAY;
    else
      asm_error("unknown section type '%s'", t);
  }
  switch_section(sec);
}

static void for_each_symbol(const char *args, void (*fn)(AsmSymbol *)) {
  char *buf = tmp_strdup(args);
  char *ops[MAX_OPS];
  int n = split_operands(buf, ops);
  for (int i = 0; i < n; i++) {
    const char *rest;
    char *name = read_symbol(&rest, ops[i]);
    if (!name)
      asm_error("expected a symbol name: '%s'", ops[i]);
    fn(asm_get_symbol(name));
  }
}

static void set_global(AsmSymbol *s) {
  s->bind = ASM_STB_GLOBAL;
  s->bind_set = true;
}

static void set_weak(AsmSymbol *s) {
  s->bind = ASM_STB_WEAK;
  s->bind_set = true;
}

static void set_local(AsmSymbol *s) {
  s->bind = ASM_STB_LOCAL;
  s->bind_set = true;
}

static void set_hidden(AsmSymbol *s) {
  s->vis = ASM_STV_HIDDEN;
}

static void set_variant_pcs(AsmSymbol *s) {
  s->variant_pcs = true;
}

static void set_internal(AsmSymbol *s) {
  s->vis = ASM_STV_INTERNAL;
}

static void set_protected(AsmSymbol *s) {
  s->vis = ASM_STV_PROTECTED;
}

// "..." の C 風のエスケープを解釈してバイト列にする
static int64_t parse_string(const char **rest, const char *p, char *out) {
  p = skip_space(p);
  if (*p != '"')
    asm_error("expected a string");
  p++;
  int64_t len = 0;
  while (*p && *p != '"') {
    if (*p != '\\') {
      out[len++] = *p++;
      continue;
    }
    p++;
    switch (*p) {
    case 'n': out[len++] = '\n'; p++; break;
    case 't': out[len++] = '\t'; p++; break;
    case 'r': out[len++] = '\r'; p++; break;
    case 'b': out[len++] = '\b'; p++; break;
    case 'f': out[len++] = '\f'; p++; break;
    case 'x': {
      p++;
      int v = 0;
      while (Isxdigit(*p))
        v = v * 16 + (Isdigit(*p) ? *p - '0' : (Tolower(*p) - 'a' + 10)), p++;
      out[len++] = v;
      break;
    }
    default:
      if (*p >= '0' && *p <= '7') {
        int v = 0;
        for (int i = 0; i < 3 && *p >= '0' && *p <= '7'; i++)
          v = v * 8 + (*p++ - '0');
        out[len++] = v;
      } else {
        out[len++] = *p++;
      }
    }
  }
  if (*p != '"')
    asm_error("unterminated string");
  *rest = p + 1;
  return len;
}

static void dir_data(int size, const char *args) {
  char *buf = tmp_strdup(args);
  char *ops[MAX_OPS * 32];
  // 個数が多いことがあるので、自前で区切る
  int n = 0;
  int depth = 0;
  char *start = buf;
  for (char *p = buf;; p++) {
    if (*p == '(')
      depth++;
    else if (*p == ')')
      depth--;
    if (*p == '\0' || (*p == ',' && depth == 0)) {
      char c = *p;
      *p = '\0';
      if (*skip_space(start)) {
        if (n == (int)(sizeof(ops) / sizeof(*ops))) {
          for (int i = 0; i < n; i++) {
            Expr e = parse_expr_all(ops[i]);
            if (e.sym)
              asm_error("too many symbolic values in one directive");
            emit_le(e.val, size);
          }
          n = 0;
        }
        ops[n++] = start;
      }
      if (c == '\0')
        break;
      start = p + 1;
    }
  }
  for (int i = 0; i < n; i++) {
    expr_allow_sub = true;
    Expr e = parse_expr_all(ops[i]);
    expr_allow_sub = false;
    if (e.sub) {
      if (size != 4)
        asm_error("label difference of this size is not supported");
      asm_add_fixup(FX_DIFF32, 0, true, e.sym, e.val);
      asm_fixups[asm_nfix - 1].sub = tmp_strdup(e.sub);
      asm_get_symbol(e.sub)->referenced = true;
      emit_le(0, 4);
      continue;
    }
    if (e.sym) {
      FixKind k = size == 8 ? FX_ABS64 : size == 4 ? FX_ABS32 : size == 2 ? FX_ABS16 : FX_OTHER;
      if (k == FX_OTHER)
        asm_error("symbolic value of this size is not supported");
      asm_add_fixup(k, 0, true, e.sym, e.val);
      emit_le(0, size);
      continue;
    }
    emit_le(e.val, size);
  }
}

// .comm 名前, 大きさ[, 境界]
static void dir_comm(int n, char **ops) {
  const char *rest;
  char *sname = n ? read_symbol(&rest, ops[0]) : NULL;
  if (n < 2 || !sname)
    asm_error("bad .comm");
  AsmSymbol *s = asm_get_symbol(sname);
  int64_t size = parse_imm(ops[1]);
  int64_t align = n >= 3 ? parse_imm(ops[2]) : 1;
  if (s->bind_set && s->bind == ASM_STB_LOCAL) {
    // .local と .comm の組み合わせは .bss に置く（GNU as と同じ）
    AsmSection *save = asm_cur_sect;
    switch_section(asm_get_section(".bss"));
    do_align(align, false);
    asm_define_label(sname);
    s->type = s->type ? s->type : ASM_STT_OBJECT;
    s->size = size;
    emit_zero(size);
    asm_cur_sect = save;
    return;
  }
  s->is_common = true;
  s->defined = true;
  s->size = size;
  s->common_align = align;
  s->type = ASM_STT_OBJECT;
  if (!s->bind_set)
    s->bind = ASM_STB_GLOBAL;
}

// ディレクティブの名前の判定（2 文字目が違えば strcmp を呼ばない。名前はいつも「.」で始まる。2026-11-16）
#define DIR_IS(lit) (name[1] == (lit)[1] && !strcmp(name, lit))

// シンボルの種類・大きさ・値
static bool dir_symbol(const char *name, const char *args) {
  char *ops[MAX_OPS];
  char *buf = tmp_strdup(args);

  if (DIR_IS(".type")) {
    int n = split_operands(buf, ops);
    const char *rest;
    char *sname = n ? read_symbol(&rest, ops[0]) : NULL;
    if (n != 2 || !sname)
      asm_error("bad .type");
    const char *t = skip_space(ops[1]);
    if (*t == '@' || *t == '%')
      t++;
    AsmSymbol *s = asm_get_symbol(sname);
    if (!strcmp(t, "function"))
      s->type = ASM_STT_FUNC;
    else if (!strcmp(t, "object"))
      s->type = ASM_STT_OBJECT;
    else if (!strcmp(t, "tls_object"))
      s->type = ASM_STT_TLS;
    else if (!strcmp(t, "notype"))
      s->type = ASM_STT_NOTYPE;
    else
      asm_error("unknown symbol type '%s'", t);
    return true;
  }
  if (DIR_IS(".size")) {
    int n = split_operands(buf, ops);
    const char *rest;
    char *sname = n ? read_symbol(&rest, ops[0]) : NULL;
    if (n != 2 || !sname)
      asm_error("bad .size");
    asm_get_symbol(sname)->size = expr_const(parse_expr_all(ops[1]));
    return true;
  }
  if (DIR_IS(".set") || DIR_IS(".equ")) {
    int n = split_operands(buf, ops);
    const char *rest;
    char *sname = n ? read_symbol(&rest, ops[0]) : NULL;
    if (n != 2 || !sname)
      asm_error("bad .set");
    AsmSymbol *s = asm_get_symbol(sname);
    Expr e = parse_expr_all(ops[1]);
    if (e.sym) {
      if (e.val)
        asm_error(".set with an offset is not supported");
      s->equ = strdup(e.sym);
      asm_get_symbol(e.sym)->referenced = true;
    } else {
      s->defined = true;
      s->sect = NULL;
      s->value = e.val;
    }
    return true;
  }
  if (DIR_IS(".comm")) {
    dir_comm(split_operands(buf, ops), ops);
    return true;
  }
  return false;
}

// 中身を置くもの
static bool dir_contents(const char *name, const char *args) {
  char *ops[MAX_OPS];
  char *buf = tmp_strdup(args);

  if (DIR_IS(".zero") || DIR_IS(".space") || DIR_IS(".skip")) {
    int n = split_operands(buf, ops);
    int64_t size = parse_imm(ops[0]);
    int64_t fill = n >= 2 ? parse_imm(ops[1]) : 0;
    if (fill) {
      for (int64_t i = 0; i < size; i++)
        emit_le(fill, 1);
    } else {
      emit_zero(size);
    }
    return true;
  }
  if (DIR_IS(".byte"))  { dir_data(1, args); return true; }
  if (DIR_IS(".hword") || DIR_IS(".short") || DIR_IS(".2byte")) {
    dir_data(2, args);
    return true;
  }
  if (DIR_IS(".word") || DIR_IS(".long") || DIR_IS(".int") ||
      DIR_IS(".4byte")) {
    dir_data(4, args);
    return true;
  }
  if (DIR_IS(".xword") || DIR_IS(".quad") || DIR_IS(".8byte") ||
      DIR_IS(".dword")) {
    dir_data(8, args);
    return true;
  }
  if (DIR_IS(".inst")) {
    int n = split_operands(buf, ops);
    for (int i = 0; i < n; i++)
      emit32(parse_imm(ops[i]));
    return true;
  }
  if (DIR_IS(".ascii") || DIR_IS(".asciz") || DIR_IS(".string")) {
    const char *p = args;
    char *out = tmp_alloc(strlen(args) + 1);
    for (;;) {
      int64_t len = parse_string(&p, p, out);
      emit_bytes(out, len);
      if (strcmp(name, ".ascii"))
        emit_le(0, 1);
      p = skip_space(p);
      if (*p != ',')
        break;
      p++;
    }
    return true;
  }
  if (DIR_IS(".balign") || DIR_IS(".p2align") || DIR_IS(".align")) {
    int n = split_operands(buf, ops);
    if (n < 1)
      asm_error("missing alignment");
    int64_t v = parse_imm(ops[0]);
    // AArch64 の GNU as では .align は 2 のべき乗の指数
    int64_t align = DIR_IS(".balign") ? v : (1LL << v);
    if (n >= 2 && *skip_space(ops[1]) && parse_imm(ops[1]) != 0)
      asm_error("alignment fill value is not supported");
    do_align(align, true);
    return true;
  }
  return false;
}

bool asm_directive(const char *name, const char *args) {
  if (DIR_IS(".slimcc_frag")) {
    assemble_frag(atoi(args));
    return true;
  }
  if (DIR_IS(".slimcc_line")) {   // 今までのコード生成の行の印（ファイルの番号 行）
    char *end;
    long file = strtol(args, &end, 10);
    note_line((uint16_t)file, (uint32_t)strtol(end, NULL, 10));
    return true;
  }

  if (DIR_IS(".text") || DIR_IS(".data") || DIR_IS(".bss")) {
    switch_section(asm_get_section(name));
    return true;
  }
  if (DIR_IS(".section") || DIR_IS(".pushsection")) {
    dir_section(args);
    return true;
  }
  if (DIR_IS(".previous") || DIR_IS(".popsection")) {
    if (asm_prev_sect)
      switch_section(asm_prev_sect);
    return true;
  }
  if (DIR_IS(".globl") || DIR_IS(".global")) { for_each_symbol(args, set_global); return true; }
  if (DIR_IS(".weak"))      { for_each_symbol(args, set_weak); return true; }
  if (DIR_IS(".local"))     { for_each_symbol(args, set_local); return true; }
  if (DIR_IS(".hidden"))    { for_each_symbol(args, set_hidden); return true; }
  if (DIR_IS(".variant_pcs")) { for_each_symbol(args, set_variant_pcs); return true; }
  if (DIR_IS(".internal"))  { for_each_symbol(args, set_internal); return true; }
  if (DIR_IS(".protected")) { for_each_symbol(args, set_protected); return true; }
  if (dir_symbol(name, args))
    return true;
  if (dir_contents(name, args))
    return true;
  if (DIR_IS(".tlsdesccall")) {
    const char *rest;
    char *sname = read_symbol(&rest, args);
    if (!sname)
      asm_error("bad .tlsdesccall");
    asm_add_fixup(FX_OTHER, R_TLSDESC_CALL, false, sname, 0);
    return true;
  }
  if (DIR_IS(".ltorg") || DIR_IS(".pool")) {
    asm_flush_literals(asm_cur_sect);
    return true;
  }
  if (DIR_IS(".error")) {
    const char *p = args;
    char *out = tmp_alloc(strlen(args) + 1);
    int64_t len = parse_string(&p, p, out);
    out[len] = '\0';
    asm_error("%s", out);
  }
  if (DIR_IS(".file") || DIR_IS(".loc") || DIR_IS(".ident") ||
      DIR_IS(".warning") ||
      !strncmp(name, ".cfi_", 5) || !strncmp(name, ".addrsig", 8) || DIR_IS(".arch") ||
      DIR_IS(".cpu") || DIR_IS(".nolist") || DIR_IS(".list"))
    return true;
  return false;
}
