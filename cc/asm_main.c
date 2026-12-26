// 内蔵アセンブラ: 文字列を文に分けて組み立てる流れ、始めと終わり

#include "asm_int.h"

static void assemble_stmt(char *s) {
  if (asm_defining_macro) {
    const char *t = skip_space(s);
    if (!strncmp(t, ".endm", 5) && !is_sym_char(t[5])) {
      asm_defining_macro = NULL;
      return;
    }
    if (!strncmp(t, ".macro", 6) && !is_sym_char(t[6]))
      asm_error("nested .macro is not supported");
    Macro *m = asm_defining_macro;
    size_t n = strlen(s);
    if (m->len + n + 2 > m->cap) {
      m->cap = (m->len + n + 2) * 2;
      m->body = realloc(m->body, m->cap);
    }
    memcpy(m->body + m->len, s, n);
    m->len += n;
    m->body[m->len++] = '\n';
    m->body[m->len] = '\0';
    return;
  }

  for (;;) {
    s = (char *)skip_space(s);
    if (!*s)
      return;

    // 数字のローカルラベル（1:）
    if (Isdigit(*s) && s[1] == ':') {
      int n = *s - '0';
      asm_define_label(numlabel_name(n, numlabel_count[n]++));
      s += 2;
      continue;
    }
    // ラベル（name: や "name":）
    const char *rest;
    char *name = read_symbol(&rest, s);
    if (name && *skip_space(rest) == ':') {
      asm_define_label(name);
      s = (char *)skip_space(rest) + 1;
      continue;
    }
    break;
  }

  // . = 式（位置を進める。間はゼロで埋める）
  if (s[0] == '.' && (s[1] == ' ' || s[1] == '\t' || s[1] == '=') && *skip_space(s + 1) == '=') {
    Expr e = parse_expr_all(skip_space(s + 1) + 1);
    int64_t target = e.val;
    if (e.sym) {
      AsmSymbol *sym = resolve_symbol(asm_get_symbol(e.sym));
      if (!sym->defined || sym->sect != asm_cur_sect)
        asm_error("'. =' needs a symbol defined in the current section");
      target += sym->value;
    }
    if (target < asm_cur_sect->size)
      asm_error("'. =' cannot move backwards");
    emit_zero(target - asm_cur_sect->size);
    return;
  }

  // 命令名・指示名
  char *p = s;
  while (*p && *p != ' ' && *p != '\t')
    p++;
  char *mn = tmp_strndup(s, p - s);
  char *args = (char *)skip_space(p);

  if (MN_IS(".macro")) {
    asm_dir_macro(args);
    return;
  }
  if (MN_IS(".endm"))
    asm_error(".endm without .macro");
  Macro *mac = asm_find_macro(mn);
  if (mac) {
    asm_expand_macro(mac, args);
    return;
  }

  if (mn[0] == '.') {
    if (!asm_directive(mn, args))
      asm_error("unknown directive '%s'", mn);
    return;
  }

  char *ops[MAX_OPS];
  int n = split_operands(tmp_strdup(args), ops);
  assemble_insn(mn, ops, n);
}

// 組み立てている文の入れ物。マクロの展開などで入れ子になるので積む。文の途中で誤りになったとき（longjmp）に、
// asm_abort が残りを捨てられるように、ここから手繰れるようにしておく
typedef struct StmtBuf StmtBuf;
struct StmtBuf {
  StmtBuf *outer;
  char buf[];
};

TLS static StmtBuf *stmt_bufs;

// いちばん内側の入れ物を cap バイトにする（old が NULL なら新しく積む）
static StmtBuf *stmt_buf_grow(StmtBuf *old, size_t cap) {
  StmtBuf *b = realloc(old, sizeof(StmtBuf) + cap);
  if (!b)
    error("out of memory");
  if (!old)
    b->outer = stmt_bufs;
  return stmt_bufs = b;
}

static void stmt_buf_pop(void) {
  StmtBuf *b = stmt_bufs;
  stmt_bufs = b->outer;
  free(b);
}

// 文字列を文（改行・;）に分けて組み立てる（かけらの文字列の行からも。インラインアセンブリは 1 行に
// ; で複数の文を書ける）
void assemble_chunk(const char *text) {
  size_t cap = 256, len = 0;
  StmtBuf *sb = stmt_buf_grow(NULL, cap);
  char *stmt = sb->buf;
  bool in_str = false;
  bool line_start = true;

  for (const char *p = text;; p++) {
    // 文の途中（行頭でなく、文字列の外）では、特別な文字（改行・;・"・/）の手前までをまとめて写す
    // （2026-11-15。前は 1 文字ずつ下の条件を全部調べていた）。特別な文字からは下で今までどおり
    if (!in_str && !line_start) {
      const char *q = p;
      while (*q && *q != '\n' && *q != ';' && *q != '"' && *q != '/')
        q++;
      if (q > p) {
        size_t k = (size_t)(q - p);
        while (len + k + 2 >= cap)
          stmt = (sb = stmt_buf_grow(sb, cap *= 2))->buf;
        memcpy(stmt + len, p, k);
        len += k;
        p = q;
      }
    }
    char c = *p;
    if (!in_str && line_start && (c == ' ' || c == '\t')) {
      // 行頭の空白は残す（ラベルの判定には影響しない）
    } else if (!in_str && line_start && c == '#') {
      while (*p && *p != '\n')
        p++;
      c = *p;
    }
    if (c != ' ' && c != '\t')
      line_start = false;

    if (!in_str && c == '/' && p[1] == '/') {
      while (*p && *p != '\n')
        p++;
      c = *p;
    }
    if (c == '"' && (len == 0 || stmt[len - 1] != '\\'))
      in_str = !in_str;

    if (c == '\0' || c == '\n' || (c == ';' && !in_str)) {
      stmt[len] = '\0';
      assemble_stmt(stmt);
      len = 0;
      in_str = false;
      if (c == '\0')
        break;
      if (c == '\n') {
        asm_src_line++;
        line_start = true;
      }
      continue;
    }
    if (len + 2 >= cap)
      stmt = (sb = stmt_buf_grow(sb, cap *= 2))->buf;
    stmt[len++] = c;
  }
  stmt_buf_pop();
}

static void finish(void) {
  if (asm_defining_macro)
    asm_error(".macro without .endm");
  // 残っているリテラルプールを、各セクションの末尾に置く
  for (int i = 0; i < asm_out->nsect && asm_nlit; i++)
    asm_flush_literals(asm_out->sects[i]);

  // .set で別名にしたシンボルを、元のシンボルと同じ場所にする
  for (int i = 0; i < asm_out->nsym; i++) {
    AsmSymbol *s = asm_out->syms[i];
    if (!s->equ)
      continue;
    AsmSymbol *t = resolve_symbol(s);
    if (t->defined && !t->is_common) {
      s->defined = true;
      s->sect = t->sect;
      s->value = t->value;
      if (!s->type)
        s->type = t->type;
      if (!s->size)
        s->size = t->size;
    }
  }

  // TLS のセクションにあるシンボルの型は STT_TLS（GNU as と同じ）
  for (int i = 0; i < asm_out->nsym; i++) {
    AsmSymbol *s = asm_out->syms[i];
    if (s->defined && s->sect && (s->sect->flags & ASM_SHF_TLS) &&
        (s->type == ASM_STT_OBJECT || s->type == ASM_STT_NOTYPE))
      s->type = ASM_STT_TLS;
  }

  // 未定義で参照されたシンボルは GLOBAL（.weak を除く）
  for (int i = 0; i < asm_out->nsym; i++) {
    AsmSymbol *s = asm_out->syms[i];
    if (!s->defined && !s->bind_set)
      s->bind = ASM_STB_GLOBAL;
  }

  asm_resolve_fixups();
}

// 次の asm_assemble の行の表のファイルの名前（display_files の写し。コンパイルの状態はアセンブルの前に捨てるので、
// libslimcc.c が先に写して渡す。files と中身は malloc したもので、持ち主はこちらに移る）
TLS static char **pending_lfiles;
TLS static int pending_nlfile;

void asm_set_line_files(char **files, int n) {
  for (int i = 0; i < pending_nlfile; i++)
    free(pending_lfiles[i]);
  free(pending_lfiles);
  pending_lfiles = files;
  pending_nlfile = n;
}

// asm_assemble の途中（誤りがあると error() が longjmp で抜けるので、作りかけのものは asm_abort が捨てる）
TLS static bool assembling;

void asm_abort(void) {
  if (assembling)
    asm_free(asm_out);
  assembling = false;
  asm_set_line_files(NULL, 0);
  while (stmt_bufs)
    stmt_buf_pop();
  tmp_free_all();
}

// 次のアセンブルのために取ってある表を返す（slimcc_release）
void asm_release(void) {
  asm_abort();
  free(asm_symmap.buckets);
  free(asm_sectmap.buckets);
  asm_symmap = asm_sectmap = (HashMap){0};
  free(asm_fixups);
  asm_fixups = NULL;
  asm_nfix = asm_capfix = 0;
  free(asm_literals);
  asm_literals = NULL;
  asm_nlit = asm_caplit = 0;
  asm_free_macros();
}

AsmObj *asm_assemble(const char *text, const char *filename) {
  tmp_free_all();
  free(asm_symmap.buckets);
  free(asm_sectmap.buckets);
  asm_out = calloc(1, sizeof(AsmObj));
  assembling = true;
  asm_symmap = (HashMap){0};
  asm_sectmap = (HashMap){0};
  // 記号の表は、文字列の長さから数を見込んで最初から大きく（何度も作り直さない。2026-11-16）
  {
    size_t want = strlen(text) / 16 + (size_t)slimcc_frag_nrecs() / 4 + 256;
    int cap = 256;
    while (cap < (int)want && cap < (1 << 16))
      cap *= 2;
    hashmap_reserve(&asm_symmap, cap);
  }
  asm_nfix = 0;
  free(asm_literals);
  asm_literals = NULL;
  asm_nlit = asm_caplit = asm_literal_id = 0;
  asm_free_macros();
  memset(numlabel_count, 0, sizeof(numlabel_count));
  asm_src_name = filename;
  asm_prev_sect = NULL;

  // GNU as と同じく、.text、.data、.bss を最初に作る
  asm_get_section(".text");
  asm_get_section(".data");
  asm_get_section(".bss");
  asm_cur_sect = asm_out->sects[0];

  assemble_text(text);
  finish();
  // 行の表があれば、ファイルの名前（asm_set_line_files で受け取ったもの）を持たせる
  bool has_lines = false;
  for (int i = 0; i < asm_out->nsect; i++)
    has_lines |= asm_out->sects[i]->nline > 0;
  if (has_lines) {
    asm_out->lfiles = pending_lfiles;
    asm_out->nlfile = pending_nlfile;
  } else {
    for (int i = 0; i < pending_nlfile; i++)
      free(pending_lfiles[i]);
    free(pending_lfiles);
  }
  pending_lfiles = NULL;
  pending_nlfile = 0;
  tmp_free_all();
  // セクション名の表は ELF の書き出し（find_section）で使うので残す
  free(asm_symmap.buckets);
  asm_symmap = (HashMap){0};
  assembling = false;
  return asm_out;
}

void asm_free(AsmObj *o) {
  if (!o)
    return;
  for (int i = 0; i < o->nsect; i++) {
    free(o->sects[i]->name);
    free(o->sects[i]->data);
    free(o->sects[i]->rels);
    free(o->sects[i]->lines);
    free(o->sects[i]);
  }
  for (int i = 0; i < o->nlfile; i++)
    free(o->lfiles[i]);
  free(o->lfiles);
  for (int i = 0; i < o->nsym; i++) {
    free(o->syms[i]->name);
    free(o->syms[i]->equ);
    free(o->syms[i]);
  }
  free(o->sects);
  free(o->syms);
  for (int i = 0; i < o->nstr; i++)
    free(o->strs[i]);
  free(o->strs);
  if (o == asm_out) {
    free(asm_sectmap.buckets);
    asm_sectmap = (HashMap){0};
    asm_out = NULL;
  }
  free(o);
}
