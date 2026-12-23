// 字句解析: 字句を作る、名前・記号・キーワード

#include "tok_int.h"

Token *new_token(TokenKind kind, const char *start, const char *end) {
  Token *tok;
  if ((tok = tok_freelist))
    tok_freelist = tok->next;
  else
    tok = alloc_token();
  // 0 にしてから書く代わりに、まとめて書く（memset・calloc を呼ばない。2026-12-18）
  *tok = (Token){
    .kind = kind,
    .loc = start,
    .len = end - start,
    .file = current_file,
    .at_bol = at_bol,
    .has_space = has_space,
    .alloc_next = last_alloc_tok,
  };
  at_bol = has_space = false;
  last_alloc_tok = tok;
  return tok;
}

// 名前に使う文字（英数字・_・$）
static const bool ident_char[256] = {
  ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
  ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
  ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
  ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
  ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
  ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
  ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
  ['_'] = 1, ['$'] = 1,
};

static Token *read_ident_slow(const char *start, const char *p) {
  bool has_ucn = false;
  bool invalid = false;

  for (;;) {
    if (Is_c_ident(*p)) {
      p++;
      continue;
    }
    if (*p == '\\' && read_ucn(&p, p + 1, &(uint32_t){0}, &invalid)) {
      has_ucn = true;
      continue;
    }
    if ((unsigned char)*p >= 128) {
      const char *pos;
      uint32_t c = decode_utf8(&pos, p);
      if (!(p == start ? is_ident1(c) : is_ident2(c)))
        invalid = true;
      p = pos;
      continue;
    }
    break;
  }

  if (p == start)
    return NULL;

  if (invalid)
    return new_token(TK_INVALID, start, p);

  Token *tok = new_token(TK_IDENT, start, p);
  tok->has_ucn = has_ucn;
  return tok;
}

Token *read_ident(const char *start) {
  // ふつうの名前は、読みながら名前の表のハッシュも計算する（tok_hash と同じ値。後で読み直さない。2026-12-22）
  uint32_t hash = HASH_INIT;
  const char *p = start;
  for (; ident_char[(unsigned char)*p]; p++)
    hash = hash_step(hash, *p);
  if (p == start || *p == '\\' || (unsigned char)*p >= 128)
    return read_ident_slow(start, p);
  Token *tok = new_token(TK_IDENT, start, p);
  tok->hash = hash;
  return tok;
}

int read_punct(const char *p, TokenKind *k) {
  switch (*p) {
  case '(': return *k = TK_LPAREN, 1;
  case ')': return *k = TK_RPAREN, 1;
  case ',': return *k = TK_COMMA, 1;
  case ';': return *k = TK_SEMI, 1;
  case '?': return *k = TK_QMARK, 1;
  case '[': return *k = TK_LBRACK, 1;
  case ']': return *k = TK_RBRACK, 1;
  case '{': return *k = TK_LCURLY, 1;
  case '}': return *k = TK_RCURLY, 1;
  case '~': return *k = TK_BITNOT, 1;
  case '@':
  case '`': return *k = TK_PUNCT, 1;
  case '!': return (p[1] == '=') ? (*k = TK_NOT_EQ, 2) : (*k = TK_NOT, 1);
  case '*': return (p[1] == '=') ? (*k = TK_MUL_EQ, 2) : (*k = TK_MUL, 1);
  case '/': return (p[1] == '=') ? (*k = TK_DIV_EQ, 2) : (*k = TK_DIV, 1);
  case '^': return (p[1] == '=') ? (*k = TK_XOR_EQ, 2) : (*k = TK_XOR, 1);
  case '=': return (p[1] == '=') ? (*k = TK_EQ2, 2) : (*k = TK_EQ, 1);
  case '#': return (p[1] == '#') ? (*k = TK_HASH2, 2) : (*k = TK_HASH, 1);
  case '.': return Startswith2(p + 1, '.', '.') ? (*k = TK_DOT3, 3) : (*k = TK_DOT, 1);
  case '&':
    switch (p[1]) {
    case '&': return *k = TK_AND2, 2;
    case '=': return *k = TK_AND_EQ, 2;
    default:  return *k = TK_AND, 1;
    }
  case '+':
    switch (p[1]) {
    case '+': return *k = TK_ADD2, 2;
    case '=': return *k = TK_ADD_EQ, 2;
    default:  return *k = TK_ADD, 1;
    }
  case '-':
    switch (p[1]) {
    case '>': return *k = TK_ARROW, 2;
    case '-': return *k = TK_SUB2, 2;
    case '=': return *k = TK_SUB_EQ, 2;
    default:  return *k = TK_SUB, 1;
    }
  case '|':
    switch (p[1]) {
    case '|': return *k = TK_OR2, 2;
    case '=': return *k = TK_OR_EQ, 2;
    default:  return *k = TK_OR, 1;
    }
  case ':':
    if (opt_std >= STD_C94 && p[1] == '>')
      return *k = TK_RBRACK, 2;
    return (p[1] == ':') ? (*k = TK_COLON2, 2) : (*k = TK_COLON, 1);
  case '%':
    if (opt_std >= STD_C94) {
      switch (p[1]) {
      case '>': return *k = TK_RCURLY, 2;
      case ':':
        return Startswith2(p + 2, '%', ':') ? (*k = TK_HASH2, 4) : (*k = TK_HASH, 2);
      }
    }
    return (p[1] == '=') ? (*k = TK_REM_EQ, 2) : (*k = TK_REM, 1);
  case '<':
    if (opt_std >= STD_C94) {
      switch (p[1]) {
      case '%': return *k = TK_LCURLY, 2;
      case ':': return *k = TK_LBRACK, 2;
      }
    }
    switch (p[1]) {
    case '<': return (p[2] == '=') ? (*k = TK_LANGLE2_EQ, 3) : (*k = TK_LANGLE2, 2);
    case '=': return *k = TK_LANGLE_EQ, 2;
    default:  return *k = TK_LANGLE, 1;
    }
  case '>':
    switch (p[1]) {
    case '>': return (p[2] == '=') ? (*k = TK_RANGLE2_EQ, 3) : (*k = TK_RANGLE2, 2);
    case '=': return *k = TK_RANGLE_EQ, 2;
    default:  return *k = TK_RANGLE, 1;
    }
  }
  return 0;
}

// キーワードの表（opt_std で中身が変わるので、tokenize_reset で作り直す）
TLS HashMap keyword_map;

// filter_digit_sep の作業用バッファ（tokenize_reset で捨てる）
TLS char *digit_sep_buf;
TLS size_t digit_sep_buflen;

// キーワードでない名前を、表を見る前に外すためのビットの表（pp_int.h の macro_filter と同じ）
#define KEYWORD_FILTER_BITS 2048
TLS static uint8_t keyword_filter[KEYWORD_FILTER_BITS / 8];
static uint32_t keyword_bit(uint32_t hash) {
  return (hash ^ hash >> 11) & (KEYWORD_FILTER_BITS - 1);
}

static void init_keywords(void) {
  hashmap_reserve(&keyword_map, 256);     // 約 110 個。大きくしながら作り直さない
  hashmap_put(&keyword_map, "return", (void *)TK_return);
  hashmap_put(&keyword_map, "if", (void *)TK_if);
  hashmap_put(&keyword_map, "else", (void *)TK_else);
  hashmap_put(&keyword_map, "for", (void *)TK_for);
  hashmap_put(&keyword_map, "while", (void *)TK_while);
  hashmap_put(&keyword_map, "do", (void *)TK_do);
  hashmap_put(&keyword_map, "goto", (void *)TK_goto);
  hashmap_put(&keyword_map, "break", (void *)TK_break);
  hashmap_put(&keyword_map, "continue", (void *)TK_continue);
  hashmap_put(&keyword_map, "switch", (void *)TK_switch);
  hashmap_put(&keyword_map, "case", (void *)TK_case);
  hashmap_put(&keyword_map, "default", (void *)TK_default);
  hashmap_put(&keyword_map, "sizeof", (void *)TK_sizeof);
  hashmap_put(&keyword_map, "_Generic", (void *)TK_Generic);
  hashmap_put(&keyword_map, "_Countof", (void *)TK_Countof);

  hashmap_put(&keyword_map, "__func__", (void *)TK_FUNCTION);
  hashmap_put(&keyword_map, "__FUNCTION__", (void *)TK_FUNCTION);

  hashmap_put(&keyword_map, "__label__", (void *)TK_GNU_label);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "alignof", (void *)TK_alignof);
  hashmap_put(&keyword_map, "__alignof", (void *)TK_alignof);
  hashmap_put(&keyword_map, "__alignof__", (void *)TK_alignof);
  hashmap_put(&keyword_map, "_Alignof", (void *)TK_alignof);

  if (opt_gnu_keywords)
    hashmap_put(&keyword_map, "asm", (void *)TK_asm);
  hashmap_put(&keyword_map, "__asm", (void *)TK_asm);
  hashmap_put(&keyword_map, "__asm__", (void *)TK_asm);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "static_assert", (void *)TK_static_assert);
  hashmap_put(&keyword_map, "_Static_assert", (void *)TK_static_assert);

  if (opt_std >= STD_C23) {
    hashmap_put(&keyword_map, "true", (void *)TK_true);
    hashmap_put(&keyword_map, "false", (void *)TK_false);
    hashmap_put(&keyword_map, "nullptr", (void *)TK_nullptr);
  }

  if (opt_fdefer_ts)
    hashmap_put(&keyword_map, "defer", (void *)TK_defer);
  hashmap_put(&keyword_map, "_Defer", (void *)TK_defer);

  hashmap_put(&keyword_map, "void", (void *)TK_void);
  hashmap_put(&keyword_map, "char", (void *)TK_char);
  hashmap_put(&keyword_map, "short", (void *)TK_short);
  hashmap_put(&keyword_map, "int", (void *)TK_int);
  hashmap_put(&keyword_map, "long", (void *)TK_long);
  hashmap_put(&keyword_map, "float", (void *)TK_float);
  hashmap_put(&keyword_map, "double", (void *)TK_double);
  hashmap_put(&keyword_map, "unsigned", (void *)TK_unsigned);
  hashmap_put(&keyword_map, "struct", (void *)TK_struct);
  hashmap_put(&keyword_map, "union", (void *)TK_union);
  hashmap_put(&keyword_map, "enum", (void *)TK_enum);
  hashmap_put(&keyword_map, "typedef", (void *)TK_typedef);
  hashmap_put(&keyword_map, "static", (void *)TK_static);
  hashmap_put(&keyword_map, "extern", (void *)TK_extern);
  hashmap_put(&keyword_map, "auto", (void *)TK_auto);
  hashmap_put(&keyword_map, "register", (void *)TK_register);
  hashmap_put(&keyword_map, "_Atomic", (void *)TK_Atomic);
  hashmap_put(&keyword_map, "_Noreturn", (void *)TK_Noreturn);
  hashmap_put(&keyword_map, "_BitInt", (void *)TK_BitInt);
  hashmap_put(&keyword_map, "__int128", (void *)TK_int128);
  hashmap_put(&keyword_map, "_Complex", (void *)TK_Complex);
  hashmap_put(&keyword_map, "__complex__", (void *)TK_Complex);
  hashmap_put(&keyword_map, "__complex", (void *)TK_Complex);

  hashmap_put(&keyword_map, "__auto_type", (void *)TK_auto_type);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "alignas", (void *)TK_alignas);
  hashmap_put(&keyword_map, "_Alignas", (void *)TK_alignas);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "bool", (void *)TK_bool);
  hashmap_put(&keyword_map, "_Bool", (void *)TK_bool);

  hashmap_put(&keyword_map, "const", (void *)TK_const);
  hashmap_put(&keyword_map, "__const", (void *)TK_const);
  hashmap_put(&keyword_map, "__const__", (void *)TK_const);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "constexpr", (void *)TK_constexpr);

  if (opt_std >= STD_C99 || opt_gnu_keywords)
    hashmap_put(&keyword_map, "inline", (void *)TK_inline);
  hashmap_put(&keyword_map, "__inline", (void *)TK_inline);
  hashmap_put(&keyword_map, "__inline__", (void *)TK_inline);

  if (opt_std >= STD_C99)
    hashmap_put(&keyword_map, "restrict", (void *)TK_restrict);
  hashmap_put(&keyword_map, "__restrict", (void *)TK_restrict);
  hashmap_put(&keyword_map, "__restrict__", (void *)TK_restrict);

  hashmap_put(&keyword_map, "signed", (void *)TK_signed);
  hashmap_put(&keyword_map, "__signed", (void *)TK_signed);
  hashmap_put(&keyword_map, "__signed__", (void *)TK_signed);

  if (opt_std >= STD_C23 || opt_gnu_keywords)
    hashmap_put(&keyword_map, "typeof", (void *)TK_typeof);
  hashmap_put(&keyword_map, "__typeof", (void *)TK_typeof);
  hashmap_put(&keyword_map, "__typeof__", (void *)TK_typeof);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "typeof_unqual", (void *)TK_typeof_unqual);
  hashmap_put(&keyword_map, "__typeof_unqual", (void *)TK_typeof_unqual);
  hashmap_put(&keyword_map, "__typeof_unqual__", (void *)TK_typeof_unqual);

  if (opt_std >= STD_C23)
    hashmap_put(&keyword_map, "thread_local", (void *)TK_thread_local);
  hashmap_put(&keyword_map, "_Thread_local", (void *)TK_thread_local);
  hashmap_put(&keyword_map, "__thread", (void *)TK_thread_local);

  hashmap_put(&keyword_map, "volatile", (void *)TK_volatile);
  hashmap_put(&keyword_map, "__volatile", (void *)TK_volatile);
  hashmap_put(&keyword_map, "__volatile__", (void *)TK_volatile);

  for (int i = 0; i < keyword_map.capacity; i++) {
    if (keyword_map.buckets[i].key) {
      uint32_t bit = keyword_bit(keyword_map.buckets[i].hash);
      keyword_filter[bit >> 3] |= 1 << (bit & 7);
    }
  }
}

TokenKind ident_keyword(Token *tok) {
  if (keyword_map.capacity == 0)
    init_keywords();
  uint32_t hash = (uint32_t)tok_hash(tok), bit = keyword_bit(hash);
  if (!(keyword_filter[bit >> 3] >> (bit & 7) & 1))
    return TK_IDENT;    // ほとんどの名前はここで終わる
  void *val = hashmap_get2h(&keyword_map, tok->loc, tok->len, hash);
  return val ? (TokenKind)(intptr_t)val : TK_IDENT;
}
