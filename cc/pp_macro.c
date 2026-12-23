// 前処理: マクロの定義と状態、#if の式

#include "pp_int.h"

static Token *read_pp_const_expr(Token *tok) {
  Token head = {0};
  Token *cur = &head;
  Macro *start_m = locked_macros;

  for (; tok->kind != TK_EOF; pop_macro_lock(tok)) {
    if (tok->kind == TK_IDENT && !tok->dont_expand) {
      Macro *m = find_macro(tok);
      if (m && expand_macro(&tok, tok, m, false))
        continue;
    }

    switch (tok->kind) {
    case TK_IDENT:
      if (equal(tok, "defined")) {
        Token *start = tok;
        tok = tok->next;
        bool has_paren = consume_tk(&tok, tok, TK_LPAREN);

        to_pp_eval_int(start, has_macro(tok));
        cur = cur->next = start;
        tok = tok->next;
        if (has_paren)
          tok = skip_tk(tok, TK_RPAREN);
        continue;
      }
      to_pp_eval_int(tok, equal(tok, "true") && opt_std >= STD_C23);
      break;
    case TK_PP_NUM:     tok->kind = TK_PP_NUM_PPEV; break;
    case TK_CHAR_LIT:   tok->kind = TK_CHAR_LIT_PPEV; break;
    case TK_INTMAX_NUM: break;
    default:
      if (tok->kind >= TK_PUNCT && tok->kind < TK_PUNCT_END)
        break;
      error_tok(tok, "invalid token in preprocessor expression");
    }

    cur = cur->next = tok;
    tok = tok->next;
  }
  cur->next = tok;

  if (start_m != locked_macros)
    internal_error();
  return head.next;
}

int64_t eval_pp_const_expr(Token *tok) {
  Token *start = tok;
  tok = read_pp_const_expr(tok);

  if (tok->kind == TK_EOF)
    error_tok(start, "no expression");

  arena_on(&ast_arena);

  Token *end;
  int64_t val = const_expr(&end, tok);

  arena_off(&ast_arena);

  if (end->kind != TK_EOF)
    error_tok(end, "extra token");
  return val;
}

void push_cond_incl(Token *tok, bool active) {
  if (cond_incl.cnt == cond_incl.capacity)
    GrowArr(cond_incl.data, &cond_incl.capacity);

  int idx = cond_incl.cnt++;
  cond_incl.data[idx].tok = tok;
  cond_incl.data[idx].is_else = false;
  cond_incl.data[idx].been_active = active;
}

// hash は name のハッシュ（hashmap_hash の値）
static Macro *new_macro(const char *name, int len, uint64_t hash, bool is_objlike) {
  Macro *m = arena_calloc(&pp_arena, sizeof(Macro));
  m->is_objlike = is_objlike;
  hashmap_get_or_insert_h(&macros, name, len, hash)->val = m;
  uint32_t bit = macro_filter_bit((uint32_t)hash);
  macro_filter[bit >> 3] |= 1 << (bit & 7);
  return m;
}

void add_macro_param(Token **cur, Token *params, Token *tok) {
  for (Token *t = params; t != (*cur)->next; t = t->next)
    if (equal_tok(t, tok))
      error_tok(tok, "duplicated macro parameter");

  (*cur) = (*cur)->next = tok;
}

static void read_macro_params(Macro *m, Token **rest, Token *tok) {
  Token head = {0};
  Token *cur = &head;

  while (!consume_tk(rest, tok, TK_RPAREN)) {
    if (m->arg_cnt++)
      tok = skip_tk(tok, TK_COMMA);

    if (tok->kind != TK_IDENT) {
      tok = skip_tk(tok, TK_DOT3);
      *rest = skip_tk(tok, TK_RPAREN);
      TLS static Token va_args = {.loc = "__VA_ARGS__", .len = 11};
      add_macro_param(&cur, head.next, &va_args);
      m->has_va_arg = true;
      break;
    }
    if (tok->next->kind == TK_DOT3) {
      *rest = skip_tk(tok->next->next, TK_RPAREN);
      add_macro_param(&cur, head.next, tok);
      m->has_va_arg = true;
      break;
    }
    add_macro_param(&cur, head.next, tok);
    tok = tok->next;
  }
  cur->next = NULL;
  m->params = head.next;
}

static Macro *read_macro_name(Token **rest, Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "macro name must be an identifier");
  char *name = arena_copy_string(&pp_arena, tok->loc, tok->len);
  int len = tok->len;
  uint64_t hash = tok_hash(tok);
  tok = tok->next;

  bool is_funclike = !tok->has_space && tok->kind == TK_LPAREN;
  Macro *m = new_macro(name, len, hash, !is_funclike);
  if (is_funclike)
    read_macro_params(m, &tok, tok->next);
  *rest = tok;
  return m;
}

static void chk_macro_startend(Token *first, Token *last) {
  if (first->kind != TK_EOF) {
    if (first->kind == TK_HASH2)
      error_tok(first, "'##' cannot appear at start of macro");
    if (last->kind == TK_HASH2)
      error_tok(last, "'##' cannot appear at end of macro");
  }
}

void read_macro_definition(Token **rest, Token *tok) {
  Macro *m = read_macro_name(&tok, tok);
  Token *last;
  m->body = split_line2(rest, tok, &last);

  chk_macro_startend(m->body, last);
}

void read_macro_definition2(Token **rest, Token *tok) {
  Token *start = tok;
  Macro *m = read_macro_name(&tok, tok);
  tok = skip_line(tok);

  Token head = {0};
  Token *cur = &head;
  for (;; tok = tok->next) {
    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");
    if (Is_hash(tok) && equal(tok->next, "enddef"))
      break;
    cur = cur->next = tok;
    newline_to_space(cur);
  }
  cur->next = new_eof(start);
  m->body = head.next;
  *rest = skip_line(tok->next->next);

  chk_macro_startend(m->body, cur);
}

void define_macro_cli(const char *str) {
  TLS static File file = {.name = "<command-line>", .is_placeholder = true};
  file.contents = str;
  Token *tok = tokenize(&file, NULL, NULL);
  file.contents = NULL;

  Macro *m = read_macro_name(&tok, tok);

  Token head = {0};
  Token *cur = &head;
  bool has_eq = false;
  for (; tok->kind != TK_EOF;) {
    if (!has_eq && consume_tk(&tok, tok, TK_EQ)) {
      tok->has_space = true;
      has_eq = true;
      continue;
    }
    cur = cur->next = tok;
    tok = tok->next;
  }
  if (!has_eq) {
    cur = cur->next = make_token("1", tok, NULL);
    cur->has_space = true;
  }
  cur->next = tok;
  m->body = head.next;
}

void define_macro(const char *name, const char *buf) {
  TLS static File file = {.name = "<built-in>", .is_placeholder = true};
  file.contents = buf;
  int len = strlen(name);
  new_macro(name, len, hashmap_hash(name, len), true)->body = tokenize(&file, NULL, NULL);
  file.contents = NULL;
}

void undef_macro(const char *name) {
  hashmap_delete(&macros, name);
}

void add_builtin(const char *name, macro_handler_fn *fn, bool align) {
  int len = strlen(name);
  Macro *m = new_macro(name, len, hashmap_hash(name, len), true);
  m->handler = fn;
  m->align = align;
}
