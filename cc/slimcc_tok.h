// 字句（tok_*.c）と前処理（pp_*.c）。slimcc.h が読む（単独では使わない）
#pragma once

//
// tokenize.c
//

typedef enum {
  TK_IDENT,   // Identifiers
  TK_KEYWORD, // Keywords
  TK_STR,     // String literals
  TK_ASM_STR,
  TK_CHAR_LIT, // Character literals
  TK_CHAR_LIT_PPEV = TK_CHAR_LIT + 1,
  TK_PP_NUM, // Preprocessing numbers
  TK_PP_NUM_PPEV = TK_PP_NUM + 1,
  TK_INTMAX_NUM,
  TK_FMARK,  // Filemarkers for -E
  TK_PMARK,  // Placermarkers
  TK_ATTR,   // GNU attribute
  TK_BATTR,  // C23 attribute
  TK_PRAGMA, // #pragma's
  TK_EOF,    // End-of-file markers
  TK_INVALID,

  // Punctuators
  TK_PUNCT,
  TK_LPAREN,
  TK_RPAREN,
  TK_COMMA,
  TK_SEMI,
  TK_QMARK,
  TK_LBRACK,
  TK_RBRACK,
  TK_LCURLY,
  TK_RCURLY,
  TK_BITNOT,
  TK_LANGLE,
  TK_LANGLE_EQ,
  TK_LANGLE2,
  TK_RANGLE,
  TK_RANGLE_EQ,
  TK_RANGLE2,
  TK_NOT,
  TK_NOT_EQ,
  TK_REM,
  TK_MUL,
  TK_DIV,
  TK_XOR,
  TK_EQ2,
  TK_HASH,
  TK_HASH2,
  TK_DOT,
  TK_DOT3,
  TK_COLON,
  TK_COLON2,
  TK_AND,
  TK_AND2,
  TK_ADD,
  TK_ADD2,
  TK_SUB,
  TK_SUB2,
  TK_OR,
  TK_OR2,
  TK_ARROW,

  TK_EQ,
  TK_ADD_EQ,
  TK_SUB_EQ,
  TK_MUL_EQ,
  TK_DIV_EQ,
  TK_REM_EQ,
  TK_AND_EQ,
  TK_OR_EQ,
  TK_XOR_EQ,
  TK_LANGLE2_EQ,
  TK_RANGLE2_EQ,

  TK_PUNCT_END,

  TK_return,
  TK_if,
  TK_else,
  TK_for,
  TK_while,
  TK_do,
  TK_goto,
  TK_break,
  TK_continue,
  TK_switch,
  TK_case,
  TK_default,
  TK_sizeof,
  TK_Generic,
  TK_Countof,
  TK_alignof,
  TK_asm,
  TK_static_assert,
  TK_true,
  TK_false,
  TK_nullptr,
  TK_defer,
  TK_FUNCTION,
  TK_GNU_label,

  TK_TYPEKW,
  TK_void,
  TK_char,
  TK_short,
  TK_int,
  TK_long,
  TK_float,
  TK_double,
  TK_unsigned,
  TK_struct,
  TK_union,
  TK_enum,
  TK_typedef,
  TK_static,
  TK_extern,
  TK_auto,
  TK_register,
  TK_Atomic,
  TK_Noreturn,
  TK_BitInt,
  TK_int128,
  TK_Complex,
  TK_auto_type,
  TK_alignas,
  TK_bool,
  TK_const,
  TK_constexpr,
  TK_inline,
  TK_restrict,
  TK_signed,
  TK_typeof,
  TK_typeof_unqual,
  TK_thread_local,
  TK_volatile,
  TK_TYPEKW_END,
} TokenKind;

typedef enum {
  INCL_ABS = -2,
  INCL_REL = -1,
} InclIdx;

typedef struct File File;
struct File {
  const char *name;
  const char *contents;
  int file_no;

  int display_file_no;
  int line_delta;
  InclIdx incl_idx;
  bool is_syshdr;
  bool is_placeholder;
};

typedef struct Token Token;
struct Token {
  Token *next;
  TokenKind kind : 16;
  bool at_bol : 1;      // True if this token is at beginning of line
  bool has_space : 1;   // True if this token follows a space character
  bool dont_expand : 1; // True if a macro name is encountered during its expansion
  bool is_incl_guard : 1;
  bool is_root : 1;
  bool is_live : 1;
  bool has_ucn : 1;
  int len;         // Token length
  const char *loc; // Token location
  File *file;
  Token *origin; // If this is expanded from a macro, the original token
  int line_no;   // Line number
  int display_line_no;
  int display_file_no;
  uint32_t hash;   // loc・len の名前の表のハッシュ（下位 32 ビット。0 はまだ。tok_hash。2026-11-16）
  Type *ty; // Used if TK_INT_NUM or TK_STR
  ANON_UNION_START
  Token *attr_next;
  Token *alloc_next;
  ANON_UNION_END
  ANON_UNION_START
  int64_t ival; // If kind is TK_INT_NUM, its value
  char *str;    // String literal contents including terminating '\0'
  Token *label_next;
  ANON_UNION_END
};

// 名前の表のハッシュ（FNV-1 の 64 ビット版の下位 32 ビット。hashmap.c の fnv_hash）を 1 文字進める
#define HASH_INIT 0x84222325u
static inline uint32_t hash_step(uint32_t hash, char c) {
  return (hash * 0x1b3) ^ (unsigned char)c;
}

// トークンの名前のハッシュ（覚えておき、名前の表を何度も引くときに計算し直さない）。表の枠は 2^32 より
// 少ないので、下位 32 ビットだけで同じ場所を探す
static inline uint64_t tok_hash(Token *tok) {
  if (!tok->hash)
    tok->hash = (uint32_t)hashmap_hash(tok->loc, tok->len);
  return tok->hash;
}

// 字句の名前で引く（覚えてあるハッシュを使う）
static inline HashEntry *hashmap_tok_entry(HashMap *map, Token *tok) {
  return hashmap_get_or_insert_h(map, tok->loc, tok->len, tok_hash(tok));
}

NORETURN void error_ice(const char *file, int32_t line);
NORETURN void error(const char *fmt, ...) FMTCHK(1, 2);
NORETURN void error_at(const char *loc, const char *fmt, ...) FMTCHK(2, 3);
NORETURN void error_tok(Token *tok, const char *fmt, ...) FMTCHK(2, 3);
void warn_tok(Token *tok, const char *fmt, ...) FMTCHK(2, 3);
void notice_tok(Token *tok, const char *fmt, ...) FMTCHK(2, 3);
void verror_at_tok(Token *tok, const char *fmt, va_list ap);
NORETURN void error_expected(Token *tok, const char *what, const char *fixit);
NORETURN void error_tok_trailer(Token *tok, const char *trailer, const char *fmt, ...) FMTCHK(3, 4);
NORETURN void error_tok_replace(Token *tok, const char *name, int len, const char *fmt, ...) FMTCHK(4, 5);
NORETURN void error_tok_include(Token *tok, const char *header, const char *fmt, ...) FMTCHK(3, 4);
bool equal_rest(Token *tok, const char *op);
// 字句の綴りが op か。1 文字目が違えば関数を呼ばない（ほとんどはここで外れる）。長さ 0 の字句は op が空のときだけ
static inline bool equal(Token *tok, const char *op) {
  return op[0] == (tok->len ? tok->loc[0] : '\0') && equal_rest(tok, op);
}
bool equal_ext(Token *tok, const char *op);
Token *skip_tk(Token *tok, TokenKind);
bool consume(Token **rest, Token *tok, const char *str);
bool consume_tk(Token **rest, Token *tok, TokenKind kind);
Token *tokenize_file(const char *path, Token *tok, Token **end);
Token *tokenize_main_file(const char *path);
void ir_mem_merge(const char *fn, size_t bytes);
void ir_mem_reset(void);    // 中間表現で関数ごとに使った量の記録（cc/ir_*.c。slimcc_set_mem_hook）
void ir_mem_biggest(const char **fn, size_t *bytes);  // 本文の .c（ファイルの覚えに入れない。1 回しか読まないため）
File *new_file(const char *name, const char *contents);
int add_display_file(const char *path);
void tokenize_string_literal(Token *tok, Type *basety);
Token *tokenize(File *file, SlashDelta *delta, Token **end);
void tokenize_reset(void);
void set_memory_file(const char *name, const char *text);
void convert_pp_number(Token *tok, Node *node);
// 虚数の定数（1.0i・2.0fi。GNU の拡張）: convert_pp_imag_ok が真のときだけ読み、読んだら convert_pp_imag を真にする
extern TLS bool convert_pp_imag_ok, convert_pp_imag;
bool is_pp_number_imag(Token *tok);
bool is_pp_token_int(Token *tok);
TokenKind ident_keyword(Token *tok);
void convert_ucn_ident(Token *tok);

#define internal_error() error_ice(__FILE__, __LINE__)

//
// preprocess.c
//

void init_macros(void);
void define_macro(const char *name, const char *buf);
void define_macro_cli(const char *str);
void undef_macro(const char *name);
void dump_defines(FILE *out);
Token *preprocess(const char *file, StringArray *incls, StringArray *macros);
Token *prepare_parse(Token *tok);
void preprocess_reset(void);
void print_tokens(Token *tok, FILE *out);

// -D と -U（options.c）
typedef struct {
  const char *arg;
  bool is_def;
} MacroChange;

typedef struct {
  MacroChange *data;
  int32_t capacity;
  int32_t len;
} MacroChangeArr;

extern TLS MacroChangeArr macrodefs;
extern TLS bool opt_no_pic_macros;
void macrochange_push(MacroChangeArr *arr, const char *arg, bool is_def);
void define_cli_macros(bool is_asm_pp);
extern TLS Token *last_alloc_tok;
extern TLS Token *tok_freelist;

// 字句 1 つの場所（中身は決まっていない）
#if defined(SLIMCC_LIBRARY)
extern TLS Token *tok_pool, *tok_pool_end;
Token *alloc_token_slow(void);
static inline Token *alloc_token(void) {
  return tok_pool < tok_pool_end ? tok_pool++ : alloc_token_slow();
}
#else
static inline Token *alloc_token(void) {
  return malloc(sizeof(Token));
}
#endif
