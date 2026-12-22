// 字句解析の本体（中の構成は tok_int.h）

#include "tok_int.h"

// Initialize line info for all tokens.
// トークンに行番号を付ける。トークンは位置の順に並んでいるので、前のトークンから次のトークンまでの
// 改行を数える（元の chibicc は 1 文字ごとに次のトークンの位置と比べていて、前処理で読むヘッダーが
// 多いと時間の 1 割ほどを占めた）
static void add_line_numbers(Token *tok, File *file, SlashDelta *dlt) {
  const char *start = file->contents;
  const char *p = start;
  int n = 1;

  const char *delta_pos = (dlt && dlt->sp && !opt_cc1_asm_pp) ? (dlt->sp[0].pos + start)
                                                              : NULL;
  int delta_cnt = 0;
  int idx = 0;
  for (; tok; tok = tok->next) {
    const char *loc = tok->loc;
    // 前の字句との間に空白がなければ、間は前の字句そのもの（字句は改行を含まない）なので数えない（2026-12-18）
    if (!tok->at_bol && !tok->has_space && p <= loc)
      p = loc;
    for (; p < loc; p++)
      n += *p == '\n';
    while (delta_pos && delta_pos <= loc) {
      delta_cnt = dlt->sp[idx++].cnt;
      delta_pos = idx < dlt->len ? dlt->sp[idx].pos + start : NULL;
    }
    tok->line_no = n;
    tok->display_line_no = delta_cnt;
  }

  if (dlt)
    free(dlt->sp);
}

void convert_ucn_ident(Token *tok) {
  const char *p = tok->loc;
  const char *end = p + tok->len;
  char *buf = calloc(1, tok->len);
  char *q = buf;

  while (p != end) {
    if (p > end)
      error_tok(tok, "invalid token");

    if (*p != '\\') {
      *q++ = *p++;
      continue;
    }
    bool invalid = false;
    uint32_t c;
    if (read_ucn(&p, p + 1, &c, &invalid) && !invalid) {
      if (c <= 0x7F)
        break;
      if (q == buf ? is_ident1(c) : is_ident2(c)) {
        q += encode_utf8(q, c);
        continue;
      }
    }
  }
  Token *orig = tok->origin;
  if (!orig) {
    orig = malloc(sizeof(Token));
    *orig = *tok;
  }
  tok->origin = orig;
  tok->loc = buf;
  tok->len = q - buf;
  tok->hash = 0;

  TLS static File file = {.name = "<ucn_buffer>", .is_placeholder = true};
  tok->file = &file;
}

// 文字列・文字の定数（p から始まるもの）。なければ NULL（tokenize と、覚えたトークンを作り直すとき）
Token *read_literal(const char *p) {
  // String literal
  if (*p == '"')
    return read_string_literal(p, p, ty_pchar);

  // UTF-8 string literal
  if (Startswith3(p, 'u', '8', '\"')) {
    if (opt_std >= STD_C23)
      return read_string_literal(p, p + 2, ty_uchar);
    return read_string_literal(p, p + 2, ty_pchar);
  }

  // UTF-16 string literal
  if (Startswith2(p, 'u', '\"'))
    return read_utf16_string_literal(p, p + 1);

  // Wide string literal
  if (Startswith2(p, 'L', '\"'))
    return read_utf32_string_literal(p, p + 1, ty_wchar_t);

  // UTF-32 string literal
  if (Startswith2(p, 'U', '\"'))
    return read_utf32_string_literal(p, p + 1, ty_char32_t);

  // Character literal
  if (*p == '\'')
    return read_char_literal(p);

  // UTF-8 character literal
  if (Startswith3(p, 'u', '8', '\'') && opt_std >= STD_C23)
    return read_unicode_char_literal(p, p + 2, ty_uchar);

  // UTF-16 character literal
  if (Startswith2(p, 'u', '\''))
    return read_unicode_char_literal(p, p + 1, ty_char16_t);

  // Wide character literal
  if (Startswith2(p, 'L', '\''))
    return read_unicode_char_literal(p, p + 1, ty_wchar_t);

  // UTF-32 character literal
  if (Startswith2(p, 'U', '\''))
    return read_unicode_char_literal(p, p + 1, ty_char32_t);
  return NULL;
}

Token *tokenize(File *file, SlashDelta *delta, Token **end) {
  current_file = file;

  const char *p = file->contents;
  Token head = {0};
  Token *cur = &head;

  at_bol = true;
  has_space = false;

  while (*p) {
    // Skip newline.
    if (*p == '\n') {
      p++;
      at_bol = true;
      has_space = false;
      continue;
    }

    // Skip whitespace characters.
    if (*p == ' ' || *p == '\t' || *p == '\v' || *p == '\f') {
      for (char c = *p; *(++p) == c;)
        ;
      has_space = true;
      continue;
    }

    // Skip line comments.
    if (Startswith2(p, '/', '/')) {
      p += 2;
      while (*p != '\n')
        p++;
      has_space = true;
      continue;
    }

    // Skip block comments.
    if (Startswith2(p, '/', '*')) {
      const char *q = p + 2;
      for (; *q; q++)
        if (Startswith2(q, '*', '/'))
          break;
      if (!*q)
        error_at(p, "unclosed block comment");
      p = q + 2;
      has_space = true;
      continue;
    }

    // Numeric literal
    const char *p2 = (*p == '.') ? p + 1 : p;
    if (Isdigit(*p2)) {
      cur = cur->next = new_pp_number(p, p2 + 1);
      p += cur->len;
      continue;
    }

    // Punctuators
    if (!Isalpha(*p)) {
      TokenKind k;
      int len = read_punct(p, &k);
      if (len) {
        cur = cur->next = new_token(k, p, p + len);
        p += len;
        continue;
      }
    }

    if (opt_cc1_asm_pp) {
      if (*p == '$') {
        cur = cur->next = new_token(TK_PUNCT, p, p + 1);
        p++;
        continue;
      }
      if (*p == '"') {
        cur = cur->next = asm_string_literal(p, '"');
        p += cur->len;
        continue;
      }
      if (*p == '\'') {
        cur = cur->next = asm_string_literal(p, '\'');
        p += cur->len;
        continue;
      }
    } else {
      Token *lit = read_literal(p);
      if (lit) {
        cur = cur->next = lit;
        p += cur->len;
        continue;
      }
    }

    // Identifier or keyword
    Token *ident = read_ident(p);
    if (ident) {
      cur = cur->next = ident;
      p += cur->len;
      continue;
    }

    if (*p == '\\') {
      cur = cur->next = new_token(TK_PUNCT, p, p + 1);
      p++;
      continue;
    }

    error_at(p, "invalid token");
  }

  if (end && cur != &head)
    *end = cur;
  cur->next = new_token(TK_EOF, p, p);
  cur->next->at_bol = true;
  add_line_numbers(head.next, file, delta);
  return head.next;
}
