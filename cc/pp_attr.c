// 前処理: 属性の選り分け、文字列の連結

#include "pp_int.h"

typedef enum {
  STR_NONE,
  STR_UTF8,
  STR_UTF16,
  STR_UTF32,
  STR_WIDE,
} StringKind;

static StringKind getStringKind(Token *tok) {
  if (!strcmp(tok->loc, "u8"))
    return STR_UTF8;

  switch (tok->loc[0]) {
  case '"': return STR_NONE;
  case 'u': return STR_UTF16;
  case 'U': return STR_UTF32;
  case 'L': return STR_WIDE;
  }
  internal_error();
}

// Concatenate adjacent string literals into a single string literal
// as per the C spec.
static void join_adjacent_string_literals(Token *tok) {
  Token *end = tok->next->next;
  while (end->kind == TK_STR)
    end = end->next;

  // If regular string literals are adjacent to wide string literals,
  // regular string literals are converted to the wide type.
  StringKind kind = getStringKind(tok);
  Type *basety = tok->ty->base;

  for (Token *t = tok->next; t != end; t = t->next) {
    StringKind k = getStringKind(t);
    if (kind == STR_NONE) {
      kind = k;
      basety = t->ty->base;
    } else if (k != STR_NONE && kind != k) {
      error_tok(t, "unsupported non-standard concatenation of string literals");
    }
  }

  if (basety->size > 1)
    for (Token *t = tok; t != end; t = t->next)
      if (t->ty->base->size == 1)
        tokenize_string_literal(t, basety);

  // Concatenate adjacent string literals.
  int len = tok->ty->array_len;
  for (Token *t = tok->next; t != end; t = t->next)
    len = len + t->ty->array_len - 1;

  char *buf = calloc(basety->size, len);

  int i = 0;
  for (Token *t = tok; t != end; t = t->next) {
    memcpy(buf + i, t->str, t->ty->size);
    i = i + t->ty->size - t->ty->base->size;
  }

  tok->ty = array_of(basety, len);
  tok->str = buf;
  tok->next = end;
}

static bool is_gnu_attr(Token *tok) {
#define PutAttr(str)                             \
  do {                                           \
    hashmap_put(&attr_map, str, (void *)1);           \
    hashmap_put(&attr_map, "__" str "__", (void *)1); \
  } while (0)

  if (attr_map.capacity == 0) {
    PutAttr("alias");
    PutAttr("aligned");
    PutAttr("cleanup");
    PutAttr("common");
    PutAttr("nocommon");
    PutAttr("constructor");
    PutAttr("destructor");
    PutAttr("gnu_inline");
    PutAttr("mode");
    PutAttr("naked");
    PutAttr("noinline");
    PutAttr("noreturn");
    PutAttr("packed");
    PutAttr("returns_twice");
    PutAttr("section");
    PutAttr("used");
    PutAttr("weak");

    if (!opt_disable_visibility)
      PutAttr("visibility");
    if (opt_fake_always_inline)
      PutAttr("always_inline");
  }
  return hashmap_get2h(&attr_map, tok->loc, tok->len, tok_hash(tok));
}

bool is_supported_attr(Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected attribute name");

  return is_gnu_attr(tok);
}

const char *supported_c_attr(Token **rest, Token *tok) {
  Token *vendor = NULL;
  if (tok->kind == TK_IDENT && tok->next->kind == TK_COLON2) {
    vendor = tok;
    tok = tok->next->next;
  }
  *rest = tok;

  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected attribute name");

  if (vendor && equal_ext(vendor, "gnu") && is_gnu_attr(tok))
    return "1";

  if (equal_ext(tok, "noreturn") || equal_ext(tok, "_Noreturn"))
    return "202311L";

  return NULL;
}

// 受け取るが、__has_attribute では知らないと答える属性。always_inline は展開できないことがある（中間表現の
// ir_can_inline）ので、必ず展開されるとみなすヘッダー（本体のない extern inline など）には使わせない（2026-12-23。
// それまでは読み捨てていて、always_inline の関数もふつうの大きさの上限で決めていた）
static bool is_hint_attr(Token *tok) {
  return equal_ext(tok, "always_inline");
}

static void filter_attr(Token *tok, Token **lst, bool is_bracket) {
  bool first = true;
  for (;; first = false) {
    bool has_comma = false;
    while (consume_tk(&tok, tok, TK_COMMA))
      has_comma = true;

    if (tok->kind == TK_EOF)
      break;
    if (!first && !has_comma)
      error_tok(tok, "expected ','");

    bool is_supported;
    if (is_bracket) {
      bool gnu = tok->kind == TK_IDENT && equal_ext(tok, "gnu") && tok->next->kind == TK_COLON2;
      is_supported = supported_c_attr(&tok, tok) || (gnu && is_hint_attr(tok));
    } else {
      is_supported = is_supported_attr(tok) || is_hint_attr(tok);
    }

    Token *start = tok;
    if (consume_tk(&tok, tok->next, TK_LPAREN))
      tok = skip_paren(tok);
    else
      tok = tok->next;

    if (is_supported) {
      Token head = {0};
      Token *cur = &head;
      for (Token *t = start; t != tok; t = t->next)
        cur = cur->next = copy_token(t);
      cur->next = new_eof(tok);

      *lst = (*lst)->attr_next = preprocess3(head.next, NULL);
      (*lst)->kind = is_bracket ? TK_BATTR : TK_ATTR;
      (*lst)->attr_next = NULL;
    }
  }
}

static void stash_attr(Token *tok, Token *head, Token **attr_cur) {
  tok->attr_next = head->attr_next;
  head->attr_next = NULL;
  *attr_cur = head;
}

static Token *free_line(Token *start, Token *tok) {
  while (!tok->next->at_bol)
    tok = tok->next;
  Token *nxt = tok->next;
  to_freelist(start, tok);
  return nxt;
}

TLS bool need_bitint;

// last があれば、終わりの印（EOF）の前の字句を入れる
Token *preprocess3(Token *tok, Token **last) {
  Token head = {0};
  Token *cur = &head;

  Token attr_head = {0};
  Token *attr_cur = &attr_head;

  while (tok->kind != TK_EOF) {
    Token *start = tok;
    // 字句ごとに比べるので、識別子で長さが合うときだけ（2026-12-18）
    if (tok->kind == TK_IDENT && (tok->len == 13 || tok->len == 11) &&
        (equal(tok, "__attribute__") || equal(tok, "__attribute"))) {
      tok = skip_tk(tok->next, TK_LPAREN);
      tok = skip_tk(tok, TK_LPAREN);
      Token *list = split_paren(&tok, tok);
      filter_attr(list, &attr_cur, false);

      Token *free_end = tok;
      tok = skip_tk(tok, TK_RPAREN);
      to_freelist(start, free_end);
      continue;
    }

    if (tok->kind == TK_LBRACK && consume_tk(&tok, tok->next, TK_LBRACK)) {
      Token *list = split_bracket(&tok, tok);
      filter_attr(list, &attr_cur, true);

      Token *free_end = tok;
      tok = skip_tk(tok, TK_RBRACK);
      to_freelist(start, free_end);
      continue;
    }

    if (Is_hash(tok) && consume(&tok, tok->next, "pragma")) {
      if (equal(tok, "pack")) {
        tok->kind = TK_PRAGMA;
        tok->at_bol = true;

        Token *end = skip_paren(skip_tk(tok->next, TK_LPAREN));
        for (Token *t = tok; t != end; t = t->next) {
          t->attr_next = NULL;
          cur = cur->next = t;
        }
        stash_attr(tok, &attr_head, &attr_cur);

        to_freelist(start, start->next);
        if (!end->at_bol) {
          warn_tok(end, "extra token");
          end = free_line(end, end);
        }
        tok = end;
        continue;
      }
      if (equal(tok, "omp") && opt_openmp) {
        // OpenMP: 行の字句を、TK_PRAGMA の omp から次の行の頭までパーサーに渡す（cc/omp*.c）
        tok->kind = TK_PRAGMA;
        tok->at_bol = true;
        Token *end = tok->next;
        while (end->kind != TK_EOF && !end->at_bol)
          end = end->next;
        for (Token *t = tok; t != end; t = t->next) {
          t->attr_next = NULL;
          need_bitint |= needs_bitint_builtins(t);
          cur = cur->next = t;
        }
        stash_attr(tok, &attr_head, &attr_cur);
        to_freelist(start, start->next);
        tok = end;
        continue;
      }
      if (equal(tok, "message"))
        notice_tok(tok, "#pragma message");

      tok = free_line(start, tok);
      continue;
    }

    switch (tok->kind) {
    case TK_PP_NUM:
      need_bitint = need_bitint || needs_bitint_builtins(tok);
      break;
    case TK_IDENT:
      if ((*tok->loc == '_' || *tok->loc == 'T') && !need_bitint)   // 頭の文字で先に外す
        need_bitint = needs_bitint_builtins(tok);
      if (tok->has_ucn)
        convert_ucn_ident(tok);
      else
        tok->kind = ident_keyword(tok);
      break;
    case TK_STR:
      if (tok->next->kind == TK_STR)
        join_adjacent_string_literals(tok);
      break;
    case TK_PUNCT:
    case TK_INVALID: {
      error_tok(tok, "invalid token");
    }
    }

    stash_attr(tok, &attr_head, &attr_cur);
    cur = cur->next = tok;
    tok = tok->next;
    continue;
  }
  cur->next = tok;
  if (last)
    *last = cur;
  return head.next;
}
