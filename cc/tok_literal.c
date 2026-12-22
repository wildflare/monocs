// 字句解析: 文字列と文字の定数

#include "tok_int.h"

static void chk_delimit_end(const char **p, bool *invalid) {
  if (**p == '}') {
    *p += 1;
    return;
  }
  *invalid = true;
}

bool read_ucn(const char **new_pos, const char *p, uint32_t *val, bool *invalid) {
  if (!Casecmp(*p, 'u'))
    return false;

  int len = (*p == 'u') ? 4 : 8;

  bool has_brace = p[1] == '{';
  p += 1 + has_brace;

  const char *end = p + len;
  uint64_t c = 0;
  for (; has_brace || p != end; p++) {
    if (!Isxdigit(*p))
      break;
    c = (c << 4) | from_hex(*p);
    if (c >> 32)
      *invalid = true;
  }

  if (has_brace)
    chk_delimit_end(&p, invalid);
  else if (p != end)
    *invalid = true;
  if ((c >= 0xD800 && c <= 0xDFFF) || (c > 0x10FFFF))
    *invalid = true;

  *val = *invalid ? 0 : c;
  *new_pos = p;
  return true;
}

static uint32_t read_escape_seq(const char **new_pos, const char *p, bool *invalid) {
  if (Inrange(*p, '0', '7')) {
    uint32_t c = *p++ - '0';
    if (Inrange(*p, '0', '7')) {
      c = (c << 3) + (*p++ - '0');
      if (Inrange(*p, '0', '7'))
        c = (c << 3) + (*p++ - '0');
    }
    *new_pos = p;
    return c;
  }

  if (*p == 'o' && p[1] == '{') {
    p += 2;
    if (!Inrange(*p, '0', '7'))
      *invalid = true;

    uint64_t c = 0;
    for (; Inrange(*p, '0', '7'); p++) {
      c = (c << 3) + *p - '0';
      if (c >> 32)
        *invalid = true;
    }

    chk_delimit_end(&p, invalid);
    *new_pos = p;
    return c;
  }

  if (*p == 'x') {
    bool has_brace = p[1] == '{';
    p += 1 + has_brace;

    if (!Isxdigit(*p))
      *invalid = true;

    uint64_t c = 0;
    for (; Isxdigit(*p); p++) {
      c = (c << 4) + from_hex(*p);
      if (c >> 32)
        *invalid = true;
    }

    if (has_brace)
      chk_delimit_end(&p, invalid);
    *new_pos = p;
    return c;
  }

  uint32_t c;
  if (read_ucn(new_pos, p, &c, invalid))
    return c;

  *new_pos = p + 1;

  switch (*p) {
  case 'a': return '\a';
  case 'b': return '\b';
  case 't': return '\t';
  case 'n': return '\n';
  case 'v': return '\v';
  case 'f': return '\f';
  case 'r': return '\r';
  // [GNU] \e for the ASCII escape character is a GNU C extension.
  case 'e': return 27;
  default:  return *p;
  }
}

Token *asm_string_literal(const char *p, char end) {
  const char *start = p++;
  bool is_closed = false;
  for (;;) {
    if (*p == end) {
      is_closed = true;
      break;
    }
    if (*p == '\n' || *p == '\0')
      break;
    if (*p == '\\')
      p++;
    p++;
  }
  Token *tok = new_token(TK_ASM_STR, start, p + is_closed);
  tok->str = arena_copy_string(&pp_arena, start + 1, p - start - 1);
  return tok;
}

// Find a closing double-quote.
static const char *string_literal_end(const char *p) {
  const char *start = p;
  for (; *p != '"'; p++) {
    if (*p == '\n' || *p == '\0')
      error_at(start, "unclosed string literal");
    if (*p == '\\')
      p++;
  }
  return p;
}

Token *read_string_literal(const char *start, const char *quote, Type *ty) {
  const char *end = string_literal_end(quote + 1);
  char *buf = calloc(1, end - quote);
  int len = 0;
  bool invalid = false;

  for (const char *p = quote + 1; p < end;) {
    if (*p == '\\') {
      uint32_t c;
      if (read_ucn(&p, p + 1, &c, &invalid)) {
        len += encode_utf8(&buf[len], c);
        continue;
      }
      c = read_escape_seq(&p, p + 1, &invalid);
      if (c >> 8)
        invalid = true;
      buf[len++] = (uint8_t)c;
      continue;
    }
    buf[len++] = *p++;
  }
  if (invalid) {
    free(buf);
    return new_token(TK_INVALID, start, end + 1);
  }
  Token *tok = new_token(TK_STR, start, end + 1);
  tok->ty = array_of(ty, len + 1);
  tok->str = buf;
  return tok;
}

// Read a UTF-8-encoded string literal and transcode it in UTF-16.
//
// UTF-16 is yet another variable-width encoding for Unicode. Code
// points smaller than U+10000 are encoded in 2 bytes. Code points
// equal to or larger than that are encoded in 4 bytes. Each 2 bytes
// in the 4 byte sequence is called "surrogate", and a 4 byte sequence
// is called a "surrogate pair".
Token *read_utf16_string_literal(const char *start, const char *quote) {
  const char *end = string_literal_end(quote + 1);
  uint16_t *buf = calloc(2, end - start);
  int len = 0;
  bool invalid = false;

  for (const char *p = quote + 1; p < end;) {
    uint32_t c;
    if (*p == '\\')
      c = read_escape_seq(&p, p + 1, &invalid);
    else
      c = decode_utf8(&p, p);

    if (c < 0x10000) {
      // Encode a code point in 2 bytes.
      buf[len++] = c;
      continue;
    }
    if (c <= 0x10ffff) {
      // Encode a code point in 4 bytes.
      c -= 0x10000;
      buf[len++] = 0xd800 + (c >> 10);
      buf[len++] = 0xdc00 + (c & 0x3ff);
      continue;
    }
    invalid = true;
  }
  if (invalid) {
    free(buf);
    return new_token(TK_INVALID, start, end + 1);
  }
  Token *tok = new_token(TK_STR, start, end + 1);
  tok->ty = array_of(ty_char16_t, len + 1);
  tok->str = (char *)buf;
  return tok;
}

// Read a UTF-8-encoded string literal and transcode it in UTF-32.
//
// UTF-32 is a fixed-width encoding for Unicode. Each code point is
// encoded in 4 bytes.
Token *read_utf32_string_literal(const char *start, const char *quote, Type *ty) {
  const char *end = string_literal_end(quote + 1);
  uint32_t *buf = calloc(4, end - quote);
  int len = 0;
  bool invalid = false;

  for (const char *p = quote + 1; p < end;) {
    if (*p == '\\')
      buf[len++] = read_escape_seq(&p, p + 1, &invalid);
    else
      buf[len++] = decode_utf8(&p, p);
  }
  if (invalid) {
    free(buf);
    return new_token(TK_INVALID, start, end + 1);
  }
  Token *tok = new_token(TK_STR, start, end + 1);
  tok->ty = array_of(ty, len + 1);
  tok->str = (char *)buf;
  return tok;
}

Token *read_char_literal(const char *start) {
  const char *p = start + 1;
  if (*p == '\'')
    error_at(p, "empty character literal");

  uint64_t val = 0;
  bool is_multi = false;
  bool invalid = false;
  for (;;) {
    if (*p == '\0')
      error_at(start, "unclosed character literal");

    uint32_t c, lim;
    if (*p == '\\') {
      c = read_escape_seq(&p, p + 1, &invalid);
      lim = 256;
    } else {
      c = decode_utf8(&p, p);
      lim = 128;
    }
    val = (val << 8) | c;
    if (val >> 32 || c >= lim)
      invalid = true;

    if (*p == '\'')
      break;
    is_multi = true;
  }
  if (invalid)
    return new_token(TK_INVALID, start, p + 1);

  if (!is_multi && !ty_pchar->is_unsigned)
    val = (uint32_t)(int8_t)val;

  Token *tok = new_token(TK_CHAR_LIT, start, p + 1);
  tok->ival = val;
  tok->ty = ty_int;
  return tok;
}

Token *read_unicode_char_literal(const char *start, const char *quote, Type *ty) {
  bool invalid = false;
  const char *p = quote + 1;
  if (*p == '\0')
    error_at(start, "unclosed character literal");

  uint32_t c;
  if (*p == '\\')
    c = read_escape_seq(&p, p + 1, &invalid);
  else
    c = decode_utf8(&p, p);

  if (*p != '\'')
    error_at(p, "invalid unicode character literal");

  if (invalid)
    return new_token(TK_INVALID, start, p + 1);

  Token *tok = new_token(TK_CHAR_LIT, start, p + 1);
  tok->ival = c;
  tok->ty = ty;
  return tok;
}

void tokenize_string_literal(Token *tok, Type *basety) {
  Token *tok2;
  if (basety->size == 2)
    tok2 = read_utf16_string_literal(tok->loc, tok->loc);
  else
    tok2 = read_utf32_string_literal(tok->loc, tok->loc, basety);
  tok->ty = tok2->ty;
  tok->str = tok2->str;
}
