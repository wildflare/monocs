// 字句解析の本体（中の構成は tok_int.h）

#include "tok_int.h"

// 字句の行番号。読みながら改行を数える（前は字句に分けた後で、注釈も含めてもう一度たどっていた。2026-12-22）
typedef struct {
  const char *start;
  int line;               // ここまでの改行の数 + 1
  // \ と改行でつないだ行（SlashDelta）。next は次に変わる位置（なければ NULL）
  const SlashDelta *dlt;
  const char *next;
  int idx;
  int cnt;
} LinePos;

static void set_line(LinePos *lp, Token *tok) {
  while (lp->next && lp->next <= tok->loc) {
    lp->cnt = lp->dlt->sp[lp->idx++].cnt;
    lp->next = lp->idx < lp->dlt->len ? lp->dlt->sp[lp->idx].pos + lp->start : NULL;
  }
  tok->line_no = lp->line;
  tok->display_line_no = lp->cnt;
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

  LinePos lp = {.start = p, .line = 1, .dlt = delta};
  if (delta && delta->sp && !opt_cc1_asm_pp)
    lp.next = p + delta->sp[0].pos;

  at_bol = true;
  has_space = false;

  while (*p) {
    // Skip newline.
    if (*p == '\n') {
      p++;
      lp.line++;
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
      p = strchr(p + 2, '\n');   // ファイルの終わりはいつも改行（tokenize_file）
      has_space = true;
      continue;
    }

    // Skip block comments.
    if (Startswith2(p, '/', '*')) {
      const char *q = p + 2;
      for (;; q++) {
        unsigned char c = *q;
        if (c > '*')
          continue;       // ほとんどの文字（英数字・漢字など）は、この 1 回の比べだけ（2026-12-23）
        if (c == '*' && q[1] == '/')
          break;
        if (c == '\n')
          lp.line++;
        else if (!c)
          error_at(p, "unclosed block comment");
      }
      p = q + 2;
      has_space = true;
      continue;
    }

    // Numeric literal
    const char *p2 = (*p == '.') ? p + 1 : p;
    if (Isdigit(*p2)) {
      cur = cur->next = new_pp_number(p, p2 + 1);
      set_line(&lp, cur);
      p += cur->len;
      continue;
    }

    // Punctuators
    if (!Isalpha(*p)) {
      TokenKind k;
      int len = read_punct(p, &k);
      if (len) {
        cur = cur->next = new_token(k, p, p + len);
        set_line(&lp, cur);
        p += len;
        continue;
      }
    }

    if (opt_cc1_asm_pp) {
      if (*p == '$') {
        cur = cur->next = new_token(TK_PUNCT, p, p + 1);
        set_line(&lp, cur);
        p++;
        continue;
      }
      if (*p == '"') {
        cur = cur->next = asm_string_literal(p, '"');
        set_line(&lp, cur);
        for (const char *end = p + cur->len; p < end; p++)
          lp.line += *p == '\n';
        continue;
      }
      if (*p == '\'') {
        cur = cur->next = asm_string_literal(p, '\'');
        set_line(&lp, cur);
        for (const char *end = p + cur->len; p < end; p++)
          lp.line += *p == '\n';
        continue;
      }
    } else {
      Token *lit = *p == '"' || *p == '\'' || *p == 'u' || *p == 'U' || *p == 'L' ? read_literal(p) : NULL;
      if (lit) {
        cur = cur->next = lit;
        set_line(&lp, cur);
        p += cur->len;
        continue;
      }
    }

    // Identifier or keyword
    Token *ident = read_ident(p);
    if (ident) {
      cur = cur->next = ident;
      set_line(&lp, cur);
      p += cur->len;
      continue;
    }

    if (*p == '\\') {
      cur = cur->next = new_token(TK_PUNCT, p, p + 1);
      set_line(&lp, cur);
      p++;
      continue;
    }

    error_at(p, "invalid token");
  }

  if (end && cur != &head)
    *end = cur;
  cur->next = new_token(TK_EOF, p, p);
  cur->next->at_bol = true;
  set_line(&lp, cur->next);
  if (delta)
    free(delta->sp);
  return head.next;
}
