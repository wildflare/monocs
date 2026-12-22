// 字句解析（tokenize.c・tok_*.c）の中だけの宣言
//
//   tokenize.c     字句に分ける本体
//   tok_diag.c     誤りの表示、字句の確かめ
//   tok_ident.c    名前・記号・キーワード
//   tok_literal.c  文字列と文字の定数
//   tok_number.c   数の定数
//   tok_file.c     ファイルを読む、読んだものの覚え、行のつなぎ
#pragma once

#include "slimcc.h"
#include <stdatomic.h>

typedef struct {
  int pos;
  int cnt;
} SlashPos;

struct SlashDelta {
  SlashPos *sp;
  int32_t capacity;
  int32_t len;
};

#define Startswith2(p, x, y) ((*(p) == x) && ((p)[1] == y))
#define Startswith3(p, x, y, z) ((*(p) == x) && ((p)[1] == y) && ((p)[2] == z))
#define Is_c_ident(c) (Isalnum(c) || (c) == '_' || (c) == '$')

// tok_diag.c
extern TLS File *current_file;
extern TLS bool at_bol;
extern TLS bool has_space;

// tok_ident.c
extern TLS HashMap keyword_map;
extern TLS char *digit_sep_buf;
extern TLS size_t digit_sep_buflen;
Token *new_token(TokenKind kind, const char *start, const char *end);
Token *read_ident(const char *p);
int read_punct(const char *p, TokenKind *k);

// tok_literal.c
bool read_ucn(const char **new_pos, const char *p, uint32_t *val, bool *invalid);
Token *asm_string_literal(const char *p, char end);
Token *read_string_literal(const char *start, const char *quote, Type *ty);
Token *read_utf16_string_literal(const char *start, const char *quote);
Token *read_utf32_string_literal(const char *start, const char *quote, Type *ty);
Token *read_char_literal(const char *start);
Token *read_unicode_char_literal(const char *start, const char *quote, Type *ty);

// tok_number.c
Token *new_pp_number(const char *start, const char *p);

// tokenize.c
Token *read_literal(const char *p);

static inline int from_hex(char c) {
  if (Inrange(c, '0', '9'))
    return c - '0';
  if (Inrange(c, 'a', 'f'))
    return c - 'a' + 10;
  return c - 'A' + 10;
}
