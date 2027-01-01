// 構文解析: __attribute__・[[...]]・#pragma pack

#include "parse_int.h"

DeferStmt *new_defr(DeferKind kind) {
  DeferStmt *defr = arena_calloc(&ast_arena, sizeof(DeferStmt));
  defr->kind = kind;
  if (fnctx->defr) {
    defr->vla = fnctx->defr->vla;
    defr->next = fnctx->defr;
  }
  fnctx->defr = defr;
  return defr;
}

Type *find_typedef(Token *tok) {
  if (tok->kind == TK_IDENT) {
    VarScope *sc = find_var(tok);
    if (sc)
      return sc->type_def;
  }
  return NULL;
}

void assembler_name(Token **rest, Token *tok, Obj *var) {
  if (tok->kind == TK_asm) {
    char *str = str_tok(&tok, skip_tk(tok->next, TK_LPAREN))->str;
    *rest = skip_tk(tok, TK_RPAREN);
    if (var->asm_name && strcmp(var->asm_name, str))
      error_tok(tok, "conflict of asm name");
    var->asm_name = str;
  }
}

bool comma_list(Token **rest, Token **tok_rest, TokenKind end, bool skip_comma) {
  Token *tok = *tok_rest;
  if (consume_tk(rest, tok, end))
    return false;
  if (skip_comma) {
    if (tok->kind != TK_COMMA) {
      // 「,」か終わりのどちらかが来るはず。終わりを書き忘れたなら前の行の終わりを指す（2026-12-03）
      const char *e = end == TK_SEMI ? ";" : end == TK_RPAREN ? ")" : end == TK_RBRACK ? "]" :
                      end == TK_RCURLY ? "}" : NULL;
      if (e) {
        char what[24];
        snprintf(what, sizeof what, "',' or '%s'", e);
        error_expected(tok, what, e);
      }
    }
    *tok_rest = skip_tk(tok, TK_COMMA);
  }
  return true;
}

bool braced_list(Token **rest, Token **tok_rest, bool skip_comma) {
  Token *tok = *tok_rest;
  if (consume_tk(rest, tok, TK_RCURLY))
    return false;

  if (skip_comma) {
    tok = skip_tk(tok, TK_COMMA);

    if (consume_tk(rest, tok, TK_RCURLY))
      return false;

    *tok_rest = tok;
  }
  return true;
}

static void pragma_pack_push(void) {
  bool init = !pack_stk.cnt;

  if (pack_stk.cnt == pack_stk.capacity)
    GrowArr(pack_stk.data, &pack_stk.capacity);

  int idx = pack_stk.cnt++;
  pack_stk.data[idx] = idx ? pack_stk.data[idx - 1] : 0;

  if (init)
    pragma_pack_push();
}

static void pragma_pack_pop(Token *tok) {
  if (pack_stk.cnt <= 1) {
    warn_tok(tok, "#pragma pack() stack empty");
    return;
  }
  pack_stk.cnt--;
}

static void pragma_pack_set(int val) {
  if (!pack_stk.cnt) {
    pragma_pack_push();
    pack_stk.cnt = 1;
  }
  pack_stk.data[pack_stk.cnt - 1] = val;
}

void pragma_pack(Token **rest, Token *tok) {
  if (equal(tok, "omp")) {      // 関数の外・構造体の中の OpenMP の指示（declare simd など）は読み捨てる
    tok = tok->next;
    while (tok->kind != TK_EOF && !tok->at_bol)
      tok = tok->next;
    *rest = tok;
    return;
  }
  if (consume(&tok, tok, "pack")) {
    tok = skip_tk(tok, TK_LPAREN);
    if (equal(tok, "pop")) {
      pragma_pack_pop(tok);
      *rest = skip_tk(tok->next, TK_RPAREN);
      return;
    }
    if (equal(tok, "push")) {
      pragma_pack_push();
      if (consume_tk(rest, tok->next, TK_RPAREN))
        return;

      tok = skip_tk(tok->next, TK_COMMA);
    }
    pragma_pack_set(tok->kind == TK_RPAREN ? 0 : align_expr(&tok, tok));
    *rest = skip_tk(tok, TK_RPAREN);
    return;
  }
  internal_error();
}

static bool get_attr_val(Token *tok, int64_t *val) {
  if (tok->kind == TK_LPAREN) {
    *val = const_expr(&tok, tok);
    return true;
  }
  return false;
}

void attr_aligned(Token *loc, TokenKind kind, int *align) {
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next) {
    if (tok->kind != kind)
      continue;
    if (equal_ext(tok, "aligned")) {
      Token *tok2;
      if (consume_tk(&tok2, tok->next, TK_LPAREN)) {
        int align2 = align_expr(&tok2, tok2);
        *align = MAX(*align, align2);
        continue;
      }
      *align = MAX(*align, 16);
    }
  }
}

static void attr_cleanup(Token *loc, TokenKind kind, Obj **fn) {
  if (*fn)
    return;
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next) {
    if (tok->kind != kind)
      continue;
    if (equal_ext(tok, "cleanup")) {
      VarScope *sc = find_var(skip_tk(tok->next, TK_LPAREN));
      if (!(sc && sc->var && sc->var->ty->kind == TY_FUNC))
        error_tok(tok, "cleanup function not found");
      *fn = sc->var;
      return;
    }
  }
}

static void apply_cdtor_attr(const char *attr_name, Token *tok, bool *is_cdtor,
                             uint16_t *priority, uint16_t pri, bool apply) {
  if (apply) {
    if (*is_cdtor && *priority != pri)
      error_tok(tok, "%s priority conflict", attr_name);
    *is_cdtor = true;
    *priority = pri;
  }
}

static void cdtor_attr(Token *loc, TokenKind kind, const char *name, bool *is_cdtor,
                       uint16_t *priority) {
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next) {
    if (tok->kind != kind)
      continue;
    if (equal_ext(tok, name)) {
      uint16_t pri = 0;
      int64_t val;
      if (get_attr_val(tok->next, &val))
        pri = MIN(val, 65535L) + 1;
      apply_cdtor_attr(name, tok, is_cdtor, priority, pri, true);
    }
  }
}

void bool_attr(Token *loc, TokenKind kind, const char *name, bool *b) {
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next) {
    if (tok->kind == kind && equal_ext(tok, name)) {
      *b = true;
      return;
    }
  }
}

static void apply_str_attr(const char *attr_name, Token *tok, char **var_str,
                           char *attr_str) {
  if (!*var_str) {
    *var_str = attr_str;
    return;
  }
  if (attr_str && strcmp(*var_str, attr_str))
    error_tok(tok, "conflict of attribute \'%s\'", attr_name);
}

static void str_attr(Token *loc, TokenKind kind, const char *name, char **str) {
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next) {
    if (tok->kind == kind && equal_ext(tok, name)) {
      Token *t;
      apply_str_attr(name, tok, str, str_tok(&t, skip_tk(tok->next, TK_LPAREN))->str);
      skip_tk(t, TK_RPAREN);
      return;
    }
  }
}

// __attribute__((mode(QI|HI|SI|DI|TI|word|pointer))): 整数の型の大きさを選ぶ（GCC と同じ。符号は元の型のまま）。
// 2026-12-13 まで読み捨てていて、mbedTLS の 128 ビットの整数（unsigned int __attribute__((mode(TI)))）が 4 バイトになった
static Token *find_mode_attr(Token *loc, TokenKind kind) {
  for (Token *tok = loc->attr_next; tok; tok = tok->attr_next)
    if (tok->kind == kind && equal_ext(tok, "mode"))
      return tok;
  return NULL;
}

static Type *apply_mode_attr(Token *mtok, Type *ty) {
  Token *t = skip_tk(mtok->next, TK_LPAREN);
  if (t->kind == TK_RPAREN || t->kind == TK_EOF)
    error_tok(t, "expected a mode name");
  char m[16];
  int len = t->len;
  const char *p = t->loc;
  if (len > 4 && !strncmp(p, "__", 2) && !strncmp(p + len - 2, "__", 2))
    p += 2, len -= 4;   // __TI__ は TI
  if (len >= (int)sizeof(m))
    error_tok(t, "unknown machine mode '%.*s'", t->len, t->loc);
  memcpy(m, p, len);
  m[len] = '\0';
  skip_tk(t->next, TK_RPAREN);
  bool is_int = is_integer(ty) && ty->kind != TY_BOOL;
  if (!is_int)
    error_tok(t, "mode '%s' applied to a non-integer type is not supported", m);
  bool u = ty->is_unsigned;
  if (!strcmp(m, "QI") || !strcmp(m, "byte"))
    return u ? ty_uchar : ty_char;
  if (!strcmp(m, "HI"))
    return u ? ty_ushort : ty_short;
  if (!strcmp(m, "SI"))
    return u ? ty_uint : ty_int;
  if (!strcmp(m, "DI") || !strcmp(m, "word") || !strcmp(m, "pointer"))
    return u ? ty_ulong : ty_long;
  if (!strcmp(m, "TI")) {
    Type *t128 = new_bitint(128, t);   // __int128 と同じ扱い（declspec の TK_int128）
    t128->is_unsigned = u;
    return t128;
  }
  error_tok(t, "unknown machine mode '%s'", m);
}

Type *mode_attr(Token *name, Token *tok, VarAttr *attr, Type *ty) {
  Token *mtok = NULL;
  if (name)
    mtok = find_mode_attr(name, TK_ATTR);
  if (!mtok && name && name->next)
    mtok = find_mode_attr(name->next, TK_BATTR);
  if (!mtok && tok)
    mtok = find_mode_attr(tok, TK_ATTR);
  if (!mtok && attr)
    mtok = attr->mode;
  return mtok ? apply_mode_attr(mtok, ty) : ty;
}

void tyspec_attr(Token *tok, VarAttr *attr, TokenKind kind) {
  if (!tok->attr_next)
    return;       // ほとんどの字句には属性が付いていない（2026-12-23）
  if (!attr->mode)
    attr->mode = find_mode_attr(tok, kind);
  attr_aligned(tok, kind, &attr->align);
  attr_cleanup(tok, kind, &attr->cleanup_fn);
  bool_attr(tok, kind, "weak", &attr->is_weak);
  bool_attr(tok, kind, "packed", &attr->is_packed);
  bool_attr(tok, kind, "common", &attr->is_common);
  bool_attr(tok, kind, "nocommon", &attr->is_nocommon);
  bool_attr(tok, kind, "gnu_inline", &attr->is_gnu_inline);
  bool_attr(tok, kind, "always_inline", &attr->is_always_inline);
  bool_attr(tok, kind, "noinline", &attr->is_noinline);
  bool_attr(tok, kind, "naked", &attr->is_naked);
  bool_attr(tok, kind, "noreturn", &attr->is_noreturn);
  bool_attr(tok, kind, "returns_twice", &attr->is_returns_twice);
  bool_attr(tok, kind, "used", &attr->is_used);
  cdtor_attr(tok, kind, "constructor", &attr->is_ctor, &attr->ctor_prior);
  cdtor_attr(tok, kind, "destructor", &attr->is_dtor, &attr->dtor_prior);
  str_attr(tok, kind, "alias", &attr->alias);
  str_attr(tok, kind, "section", &attr->section);
  str_attr(tok, kind, "visibility", &attr->visibility);
}

void symbol_attr(Token *name, Token *tok, VarAttr *attr, Obj *var) {
  if (var->asm_name && (attr->strg & SC_REGISTER))
    error_tok(tok, "global register variables not supported");

  apply_str_attr("alias", name, &var->alias_name, attr->alias);
  DeclAttr(str_attr, "alias", &var->alias_name);

  apply_str_attr("section", name, &var->section_name, attr->section);
  DeclAttr(str_attr, "section", &var->section_name);

  apply_str_attr("visibility", name, &var->visibility, attr->visibility);
  DeclAttr(str_attr, "visibility", &var->visibility);

  var->is_used |= attr->is_used;
  DeclAttr(bool_attr, "used", &var->is_used);

  var->is_weak |= attr->is_weak;
  DeclAttr(bool_attr, "weak", &var->is_weak);

  if (var->is_weak && var->is_static)
    error_tok(name, "weak declaration cannot be `static`");

  var->is_common |= attr->is_common;
  DeclAttr(bool_attr, "common", &var->is_common);

  var->is_nocommon |= attr->is_nocommon;
  DeclAttr(bool_attr, "nocommon", &var->is_nocommon);

  if (var->is_common && var->is_nocommon)
    error_tok(name, "conflict of attribute common/nocommon");
}

void func_attr(Token *name, Token *tok, VarAttr *attr, Obj *fn) {
  apply_cdtor_attr("constructor", name, &fn->is_ctor, &fn->ctor_prior, attr->ctor_prior,
                   attr->is_ctor);
  DeclAttr(cdtor_attr, "constructor", &fn->is_ctor, &fn->ctor_prior);

  apply_cdtor_attr("destructor", name, &fn->is_dtor, &fn->dtor_prior, attr->dtor_prior,
                   attr->is_dtor);
  DeclAttr(cdtor_attr, "destructor", &fn->is_dtor, &fn->dtor_prior);

  if (fn->is_ctor || fn->is_dtor)
    fn->is_used = true;

  fn->is_naked |= attr->is_naked;
  DeclAttr(bool_attr, "naked", &fn->is_naked);

  fn->is_noreturn |= attr->is_noreturn;
  DeclAttr(bool_attr, "noreturn", &fn->is_noreturn);

  fn->returns_twice |= attr->is_returns_twice;
  DeclAttr(bool_attr, "returns_twice", &fn->returns_twice);

  fn->is_always_inline |= attr->is_always_inline;
  DeclAttr(bool_attr, "always_inline", &fn->is_always_inline);

  fn->is_noinline |= attr->is_noinline;
  DeclAttr(bool_attr, "noinline", &fn->is_noinline);
}

void cleanup_attr(Token *name, Token *tok, VarAttr *attr, Obj *var) {
  Obj *fn = attr->cleanup_fn;
  DeclAttr(attr_cleanup, &fn);

  if (fn) {
    Node *n = new_node(ND_FUNCALL, tok);
    n->call.expr = new_var_node(fn, tok);
    n->call.expr->ty = fn->ty;
    note_call(n->call.expr);
    n->ty = ty_void;

    Node *arg = new_unary(ND_ADDR, new_var_node(var, tok), tok);
    add_type(arg);

    n->call.args = alloc_ast_var(arg->ty);
    n->call.args->arg_expr = arg;
    prepare_funcall(n, scope);

    DeferStmt *defr2 = new_defr(DF_CLEANUP_FN);
    defr2->cleanup_fn = n;
  }
}
