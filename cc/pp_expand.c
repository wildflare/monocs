// 前処理: マクロの展開

#include "pp_int.h"

typedef struct {
  Token *tok;
  Token *expanded;
} MacroArg;
typedef struct {
  Macro *m;
  MacroArg *args;
  bool omit_comma;
} MacroContext;

static Token *subst(Token *tok, MacroContext *ctx);

static Token *read_macro_arg_one(Token **rest, Token *tok, bool read_rest) {
  Token head = {0};
  Token *cur = &head;
  int level = 0;
  Token *start = tok;

  for (;;) {
    if (level == 0 && tok->kind == TK_RPAREN)
      break;
    if (level == 0 && !read_rest && tok->kind == TK_COMMA)
      break;

    if (tok->kind == TK_LPAREN)
      level++;
    else if (tok->kind == TK_RPAREN)
      level--;

    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    cur = cur->next = copy_token(tok);
    tok = tok->next;
  }
  cur->next = new_eof(tok);
  *rest = tok;
  return head.next;
}

static MacroContext read_macro_args(Token *tok, Macro *m) {
  MacroContext ctx = {.m = m};
  ctx.args = calloc(m->arg_cnt, sizeof(MacroArg));

  for (int idx = 0; idx < m->arg_cnt; idx++) {
    bool is_va_arg = m->has_va_arg && (idx == m->arg_cnt - 1);

    MacroArg *ap = &ctx.args[idx];
    if (is_va_arg && tok->kind == TK_RPAREN)
      ctx.omit_comma = !(is_iso_std && idx == 0);
    else if (idx)
      tok = skip_tk(tok, TK_COMMA);

    ap->tok = read_macro_arg_one(&tok, tok, is_va_arg);
  }

  skip_tk(tok, TK_RPAREN);
  return ctx;
}

Token *expand_tok(Token *tok) {
  Token head = {0};
  Token *cur = &head;
  Macro *start_m = locked_macros;

  for (; tok->kind != TK_EOF; pop_macro_lock(tok)) {
    if (tok->kind == TK_IDENT && !tok->dont_expand) {
      Macro *m = hashmap_get2h(&macros, tok->loc, tok->len, tok_hash(tok));
      if (m && expand_macro(&tok, tok, m, false))
        continue;
    }

    cur = cur->next = copy_token(tok);
    tok = tok->next;
  }
  cur->next = new_eof(tok);

  if (start_m != locked_macros)
    internal_error();
  return head.next;
}

static Token *expand_arg(MacroArg *arg) {
  if (arg->expanded)
    return arg->expanded;

  return arg->expanded = expand_tok(arg->tok);
}

static bool has_non_empty_va_arg(MacroContext *ctx, MacroArg **arg_p) {
  if (ctx->m->has_va_arg) {
    MacroArg *va = &ctx->args[ctx->m->arg_cnt - 1];
    if (arg_p)
      *arg_p = va;
    return expand_arg(va)->kind != TK_EOF;
  }
  return false;
}

static MacroArg *find_arg(Token **rest, Token *tok, MacroContext *ctx) {
  if (tok->kind != TK_IDENT)
    return NULL;

  int idx = 0;
  for (Token *t = ctx->m->params; t; t = t->next) {
    if (equal_tok(t, tok)) {
      if (rest)
        *rest = tok->next;
      return &ctx->args[idx];
    }
    idx++;
  }

  if (equal(tok, "__VA_OPT__") && tok->next->kind == TK_LPAREN) {
    MacroArg *arg = arena_malloc(&pp_arena, sizeof(MacroArg));
    arg->tok = read_macro_arg_one(&tok, tok->next->next, true);

    if (has_non_empty_va_arg(ctx, NULL))
      arg->tok = subst(arg->tok, ctx);
    else
      arg->tok = new_eof(tok);

    arg->expanded = arg->tok;
    if (rest)
      *rest = tok->next;
    return arg;
  }
  return NULL;
}

// Concatenates all tokens in `tok` and returns a new string.
char *join_tokens(Token *tok, Token *end, bool is_stringize) {
  // Compute the length of the resulting token.
  size_t len = is_stringize ? 3 : 1;

  for (Token *t = tok; t != end; t = t->next) {
    if (t->has_space && t != tok)
      len++;

    if (is_stringize) {
      switch (t->kind) {
      case TK_STR:
      case TK_CHAR_LIT:
      case TK_ASM_STR:
      case TK_INVALID:
        for (int i = 0; i < t->len; i++) {
          if (t->loc[i] == '\\' || t->loc[i] == '"')
            len++;
          len++;
        }
        continue;
      }
    }
    len += t->len;
  }

  char *buf = malloc(len);
  size_t pos = 0;
  if (is_stringize)
    buf[pos++] = '"';

  for (Token *t = tok; t != end; t = t->next) {
    if (t->has_space && t != tok)
      buf[pos++] = ' ';

    if (is_stringize) {
      switch (t->kind) {
      case TK_STR:
      case TK_CHAR_LIT:
      case TK_ASM_STR:
      case TK_INVALID:
        for (int i = 0; i < t->len; i++) {
          if (t->loc[i] == '\\' || t->loc[i] == '"')
            buf[pos++] = '\\';
          buf[pos++] = t->loc[i];
        }
        continue;
      }
    }
    memcpy(buf + pos, t->loc, t->len);
    pos += t->len;
  }

  if (is_stringize)
    buf[pos++] = '"';

  buf[pos] = '\0';
  return buf;
}

static Token *stringize(Token **rest, Token *start, MacroContext *ctx) {
  MacroArg *arg = find_arg(rest, start->next, ctx);
  if (!arg)
    error_tok(start->next, "'#' is not followed by a macro parameter");

  Token *tok = arg->tok;
  Token head = {0};
  Token *cur = &head;
  for (; tok->kind != TK_EOF; tok = tok->next)
    if (tok->kind != TK_PMARK)
      cur = cur->next = tok;
  cur->next = tok;

  return make_token(join_tokens(head.next, tok, true), start, start->next);
}

static void align_token(Token *tok1, Token *tok2) {
  tok1->at_bol = tok2->at_bol;
  tok1->has_space = tok2->has_space;
}

// Concatenate two tokens to create a new token.
static Token *paste(Token *lhs, Token *rhs) {
  char *buf = arena_format(&cc1_arena, "%.*s%.*s", lhs->len, lhs->loc, rhs->len, rhs->loc);

  Token *tok = tokenize_buf(buf, lhs, NULL);
  align_token(tok, lhs);

  if (tok->next->kind != TK_EOF) {
    if (opt_cc1_asm_pp)
      return lhs->next = tok->next;
    error_tok(lhs, "pasting forms '%s', an invalid token", buf);
  }
  if (tok->origin == lhs)
    tok->origin = copy_token(lhs);

  Token *t = lhs->alloc_next;
  *lhs = *tok;
  lhs->alloc_next = t;
  return lhs;
}

static Token *subst(Token *tok, MacroContext *ctx);

// __VA_TAIL__( の次から: 可変長の引数の残りで、マクロ（省けば自分）をもう一度展開する。残りがなければ NULL
static Token *subst_va_tail(Token **rest, Token *tok, Token *start, MacroContext *ctx) {
  Macro *tail_m = NULL;
  Token *rparen = NULL;
  if (tok->kind == TK_RPAREN) {
    tail_m = ctx->m;
    rparen = tok;
    tok = tok->next;
  } else if (tok->kind == TK_IDENT) {
    tail_m = hashmap_get2h(&macros, tok->loc, tok->len, tok_hash(tok));
    rparen = tok->next;
    tok = skip_tk(tok->next, TK_RPAREN);
  }
  if (!(tail_m && tail_m->arg_cnt))
    error_tok(start,
              "expected function-like macro with at least one named parameter");

  MacroArg *vaarg;
  *rest = tok;
  if (!has_non_empty_va_arg(ctx, &vaarg))
    return NULL;
  Token *tail_arg_tok = copy_line(&(Token *){0}, vaarg->expanded);
  find_last_tok(tail_arg_tok)->next = rparen;

  MacroContext tail_ctx = read_macro_args(tail_arg_tok, tail_m);
  for (int i = 0; i < tail_m->arg_cnt; i++)
    tail_ctx.args[i].expanded = tail_ctx.args[i].tok;

  Token *res = subst(tail_m->body, &tail_ctx);
  free(tail_ctx.args);
  return res;
}

// Replace func-like macro parameters with given arguments.
static Token *subst(Token *tok, MacroContext *ctx) {
  Token head = {0};
  Token *cur = &head;

  while (tok->kind != TK_EOF) {
    Token *start = tok;

    if (tok->kind == TK_HASH) {
      cur = cur->next = stringize(&tok, tok, ctx);
      align_token(cur, start);
      continue;
    }

    if (tok->kind == TK_COMMA && tok->next->kind == TK_HASH2 && ctx->m->has_va_arg) {
      MacroArg *arg = find_arg(NULL, tok->next->next, ctx);
      if (arg && (arg == &ctx->args[ctx->m->arg_cnt - 1])) {
        if (ctx->omit_comma) {
          tok = tok->next->next->next;
          continue;
        }
        cur = cur->next = copy_token(tok);
        tok = tok->next->next;
        continue;
      }
    }

    if (consume_tk(&tok, tok, TK_HASH2)) {
      if (cur->kind == TK_PMARK)
        continue;

      if (tok->kind == TK_HASH) {
        cur = paste(cur, stringize(&tok, tok, ctx));
        continue;
      }

      MacroArg *arg = find_arg(&tok, tok, ctx);
      if (arg) {
        if (arg->tok->kind == TK_EOF)
          continue;

        if (arg->tok->kind != TK_PMARK)
          cur = paste(cur, arg->tok);

        for (Token *t = arg->tok->next; t->kind != TK_EOF; t = t->next)
          cur = cur->next = copy_token(t);
        continue;
      }
      cur = paste(cur, tok);
      tok = tok->next;
      continue;
    }

    MacroArg *arg = find_arg(&tok, tok, ctx);
    if (arg) {
      Token *t = tok->kind == TK_HASH2 ? arg->tok : expand_arg(arg);

      if (t->kind == TK_EOF) {
        cur = cur->next = new_pmark(t);
        align_token(cur, start);
        continue;
      }
      cur = cur->next = copy_token(t);
      align_token(cur, start);

      while ((t = t->next)->kind != TK_EOF)
        cur = cur->next = copy_token(t);
      continue;
    }

    if (equal(tok, "__VA_TAIL__") && consume_tk(&tok, tok->next, TK_LPAREN)) {
      Token *tail = subst_va_tail(&tok, tok, start, ctx);
      cur->next = tail ? tail : new_pmark(tok);
      cur = tail ? find_last_tok(cur) : cur->next;
      continue;
    }

    cur = cur->next = copy_token(tok);
    tok = tok->next;
    continue;
  }

  cur->next = tok;
  return head.next;
}

static Token *insert_objlike(Token *tok, Token *stop_tok, Token *orig) {
  Token head = {0};
  Token *cur = &head;
  if (orig->origin)
    orig = orig->origin;

  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (consume_tk(&tok, tok, TK_HASH2))
      paste(cur, tok);
    else
      cur = cur->next = copy_token(tok);

    cur->origin = orig;
    cur->is_root = true;
  }
  cur->next = stop_tok;
  return head.next;
}

static Token *insert_funclike(Token *tok, Token *stop_tok, Token *orig) {
  Token head = {0};
  Token *cur = &head;
  if (orig->origin)
    orig = orig->origin;

  bool space = false;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_PMARK) {
      space |= tok->has_space;
      continue;
    }
    cur = cur->next = tok;
    cur->origin = orig;
    cur->is_root = true;
    cur->has_space |= space;
    space = false;
  }
  cur->next = stop_tok;
  return head.next;
}

static Token *prepare_funclike_args(Token *start) {
  pop_macro_lock(start);

  Token *cur = start;
  int lvl = 0;
  for (Token *tok = start->next;;) {
    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    if (!locked_macros) {
      if (Is_hash(tok)) {
        tok = directives(&cur, tok, false);
        continue;
      }
    } else {
      pop_macro_lock(tok);
      if (tok->kind == TK_IDENT) {
        Macro *m = hashmap_get2h(&macros, tok->loc, tok->len, tok_hash(tok));
        if (m && m->is_locked)
          tok->dont_expand = true;
      }
    }

    cur = cur->next = tok;
    newline_to_space(cur);

    if (lvl == 0 && tok->kind == TK_RPAREN)
      break;

    if (tok->kind == TK_LPAREN)
      lvl++;
    else if (tok->kind == TK_RPAREN)
      lvl--;

    tok = tok->next;
  }
  return cur->next;
}

static void free_funclike_args(Token *tok, Token *stop_tok) {
  while (tok != stop_tok) {
    Token *start = tok;
    Token *last = NULL;
    while (tok != stop_tok && tok->next->alloc_next == tok) {
      last = tok;
      tok = tok->next;
    }
    if (last) {
      tok->alloc_next = start->alloc_next;
      to_freelist(start, last);
      continue;
    }
    tok = tok->next;
  }
}

bool expand_macro(Token **rest, Token *tok, Macro *m, bool is_root) {
  if (m->is_locked) {
    tok->dont_expand = true;
    return false;
  }

  // Built-in dynamic macro application such as __LINE__
  if (m->handler) {
    if (m->handler == &pragma_macro && !is_root)
      return false;

    *rest = m->handler(tok);
    if (m->align)
      align_token(*rest, tok);
    return true;
  }

  // If a funclike macro token is not followed by an argument list,
  // treat it as a normal identifier.
  if (!m->is_objlike && tok->next->kind != TK_LPAREN)
    return false;

  if (!m->is_objlike && m->body->kind == TK_EOF && equal(tok, "__attribute__")) {
    const char *slash = strrchr(m->body->file->name, '/');
    if (slash && !strcmp(slash + 1, "cdefs.h")) {
      push_macro_lock(m, prepare_funclike_args(tok->next));
      return true;
    }
  }

  Token *stop_tok, *free_alloc_end;

  if (m->is_objlike) {
    stop_tok = tok->next;
    free_alloc_end = last_alloc_tok;

    *rest = insert_objlike(m->body, stop_tok, tok);
  } else {
    stop_tok = prepare_funclike_args(tok->next);
    free_alloc_end = last_alloc_tok;

    MacroContext ctx = read_macro_args(tok->next->next, m);

    if (is_root)
      free_funclike_args(tok->next, stop_tok);

    *rest = insert_funclike(subst(m->body, &ctx), stop_tok, tok);
    free(ctx.args);
  }

  if (*rest != stop_tok) {
    push_macro_lock(m, stop_tok);
    align_token(*rest, tok);
  } else {
    (*rest)->at_bol |= tok->at_bol;
    (*rest)->has_space |= tok->has_space;
  }

  {
    Token head = {0};
    Token *cur = &head;

    for (Token *t = last_alloc_tok; t != free_alloc_end;) {
      if (t->is_root) {
        t->is_root = false;
        cur = cur->alloc_next = t;
        t = t->alloc_next;
        continue;
      }
      Token *nxt = t->alloc_next;
      to_freelist(t, t);
      t = nxt;
    }
    cur->alloc_next = free_alloc_end;
    last_alloc_tok = head.alloc_next;
  }
  return true;
}
