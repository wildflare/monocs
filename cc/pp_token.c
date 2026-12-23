// 前処理: 字句の写し・作り方、行と括弧の切り出し

#include "pp_int.h"

TLS CondStack cond_incl;
TLS Macro *locked_macros;
TLS HashMap macros;
TLS uint8_t macro_filter[MACRO_FILTER_BITS / 8];
TLS HashMap pragma_once;
TLS HashMap include_guards;
TLS HashMap attr_map; // __has_attribute で使う属性名の表
TLS Token *last_alloc_tok;
TLS Token *tok_freelist;

#if defined(SLIMCC_LIBRARY)
TLS Token *tok_pool, *tok_pool_end;

// 字句は 1 つずつ確保せず、まとめて取った塊から切り出す（ゾーンがまとめて捨てる。1 つずつは解放しない）
Token *alloc_token_slow(void) {
  int n = 256;
  Token *t = malloc(sizeof(Token) * n);
  tok_pool = t + 1;
  tok_pool_end = t + n;
  return t;
}
#endif
TLS const char *base_file;
TLS const char *base_file_str;
TLS struct tm *cur_time;

Token *skip_line(Token *tok) {
  if (tok->at_bol)
    return tok;
  warn_tok(tok, "extra token");
  while (!tok->at_bol)
    tok = tok->next;
  return tok;
}

Token *get_line(Token **cur, Token *tok) {
  (*cur)->next = tok;
  do {
    (*cur) = tok;
    tok = tok->next;
  } while (!tok->at_bol);
  return tok;
}

// 使い終わった字句の並び first〜last を、使い回しの並びに入れる
void to_freelist(Token *first, Token *last) {
  if (!EAGER_FREE) {
    last->next = tok_freelist;
    tok_freelist = first;
    return;
  }
  Token *end = last->next;
  for (Token *t = first; t != end;) {
    Token *next = t->next;
    free(t);
    t = next;
  }
}

Token *copy_token(Token *tok) {
  Token *t;
  if ((t = tok_freelist))
    tok_freelist = t->next;
  else
    t = alloc_token();

  *t = *tok;
  t->alloc_next = last_alloc_tok;
  last_alloc_tok = t;
  return t;
}

Token *new_eof(Token *tok) {
  Token *t = copy_token(tok);
  t->next = NULL;
  t->kind = TK_EOF;
  t->len = 0;
  t->hash = 0;
  t->at_bol = true;
  return t;
}

static Token *to_eof(Token *tok) {
  tok->kind = TK_EOF;
  tok->len = 0;
  tok->hash = 0;
  tok->at_bol = true;
  return tok;
}

Token *add_fmark2(Token *tok, int64_t line) {
  if (opt_E && !opt_dM && !opt_P) {
    Token *t = copy_token(tok);
    t->kind = TK_FMARK;
    t->len = 0;
  t->hash = 0;
    t->line_no = line;
    t->next = tok;
    return t;
  }
  return tok;
}

Token *copy_line(Token **rest, Token *tok) {
  Token head = {0};
  Token *cur = &head;

  for (; !tok->at_bol; tok = tok->next)
    cur = cur->next = copy_token(tok);

  cur->next = new_eof(tok);
  *rest = tok;
  return head.next;
}

Token *split_line2(Token **rest, Token *tok, Token **last) {
  Token head = {.next = tok};
  Token *cur = &head;

  while (!cur->next->at_bol)
    cur = cur->next;

  if (last)
    *last = cur;
  *rest = cur->next;
  cur->next = new_eof(tok);
  return head.next;
}

Token *split_paren2(Token **rest, Token *tok, Token *next) {
  Token *start = tok;
  Token head = {0};
  Token *cur = &head;

  int level = 0;
  while (!(level == 0 && tok->kind == TK_RPAREN)) {
    if (tok->kind == TK_LPAREN)
      level++;
    else if (tok->kind == TK_RPAREN)
      level--;
    else if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    cur = cur->next = tok;
    tok = tok->next;
  }
  *rest = tok->next;
  if (next)
    cur->next = next;
  else
    cur->next = to_eof(tok);
  return head.next;
}

Token *split_bracket(Token **rest, Token *tok) {
  Token *start = tok;
  Token head = {0};
  Token *cur = &head;

  int level = 0;
  while (!(level == 0 && tok->kind == TK_RBRACK)) {
    if (tok->kind == TK_LBRACK)
      level++;
    else if (tok->kind == TK_RBRACK)
      level--;
    else if (tok->kind == TK_EOF)
      error_tok(start, "unterminated list");

    cur = cur->next = tok;
    tok = tok->next;
  }
  *rest = tok->next;
  cur->next = to_eof(tok);
  return head.next;
}

Token *tokenize_buf(const char *buf, Token *orig, Token **end) {
  if (orig->origin)
    orig = orig->origin;

  TLS static File file = {.name = "<generated>", .is_placeholder = true};
  file.contents = buf;
  Token *tok = tokenize(&file, NULL, end);
  file.contents = NULL;

  for (Token *t = tok; t->kind != TK_EOF; t = t->next)
    t->origin = orig;
  return tok;
}

char *quote_string(const char *str) {
  size_t len = strlen(str);
  char *buf = arena_malloc(&cc1_arena, len + 3);
  memcpy(buf + 1, str, len);
  buf[0] = buf[len + 1] = '"';
  buf[len + 2] = '\0';
  return buf;
}
