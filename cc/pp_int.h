// 前処理（preprocess.c・pp_*.c）の中だけの宣言
//
//   preprocess.c    始めと終わり、構文解析に渡す前の仕上げ、-E の出力
//   pp_token.c      字句の写し・作り方、行と括弧の切り出し
//   pp_macro.c      マクロの定義、状態、#if の式
//   pp_expand.c     マクロの展開
//   pp_include.c    #include・#embed
//   pp_directive.c  指示の振り分け
//   pp_builtin.c    組み込みのマクロ（__FILE__・__has_include など）
//   pp_attr.c       属性の選り分け、文字列の連結
#pragma once

#include "slimcc.h"
#include "a64/target.h"

typedef Token *macro_handler_fn(Token *);

typedef struct Macro Macro;

struct Macro {
  Token *stop_tok;
  Macro *locked_next;
  Token *params;
  Token *body;
  macro_handler_fn *handler;
  int arg_cnt;
  bool is_objlike;
  bool is_locked;
  bool has_va_arg;
  bool align;
};

typedef struct {
  Token *tok;
  bool is_else;
  bool been_active;
} CondIncl;

typedef struct {
  CondIncl *data;
  int32_t capacity;
  int32_t cnt;
} CondStack;

#define Is_hash(tok) ((tok)->kind == TK_HASH && (tok)->at_bol)

// pp_token.c
extern TLS CondStack cond_incl;
extern TLS Macro *locked_macros;
extern TLS HashMap macros;
extern TLS HashMap pragma_once;
extern TLS HashMap include_guards;
extern TLS HashMap attr_map;  // __has_attribute で使う属性名の表
extern TLS const char *base_file;
extern TLS const char *base_file_str;
extern TLS struct tm *cur_time;
Token *skip_line(Token *tok);
Token *get_line(Token **cur, Token *tok);
void to_freelist(Token *first, Token *last);
Token *copy_token(Token *tok);
Token *new_eof(Token *tok);
Token *add_fmark2(Token *tok, int64_t line);
Token *copy_line(Token **rest, Token *tok);
Token *split_line2(Token **rest, Token *tok, Token **last);
Token *split_paren2(Token **rest, Token *tok, Token *next);
Token *split_bracket(Token **rest, Token *tok);
Token *tokenize_buf(const char *buf, Token *orig, Token **end);
char *quote_string(const char *str);

// pp_macro.c
int64_t eval_pp_const_expr(Token *tok);
void push_cond_incl(Token *tok, bool active);
void read_macro_definition(Token **rest, Token *tok);
void read_macro_definition2(Token **rest, Token *tok);
void add_builtin(const char *name, macro_handler_fn *fn, bool align);

// pp_expand.c
Token *expand_tok(Token *tok);
char *join_tokens(Token *tok, Token *end, bool is_stringize);
bool expand_macro(Token **rest, Token *tok, Macro *m, bool is_root);

// pp_include.c
const char *search_include_paths2(const char *filename, const char *dir, InclIdx *idx, bool noalloc);
char *read_filename(Token **rest, Token *tok, const char **dir);
Token *include_file(Token *tok, const char *path, Token *filename_tok, InclIdx idx);
Token *embed_file(Token *cont, Token *tok, const char *path, Token *start);

// pp_directive.c
void preprocess2(Token *tok, Token **cur);
Token *directives(Token **cur, Token *start, bool is_root);

// pp_builtin.c
extern TLS uint32_t counter_val;
extern TLS char *date_str;
extern TLS char *time_str;
extern TLS const char *timestamp_str;
Token *pragma_macro(Token *start);

// pp_attr.c
bool is_supported_attr(Token *tok);
const char *supported_c_attr(Token **rest, Token *tok);
Token *preprocess3(Token *tok, Token **last);
extern TLS bool need_bitint;            // preprocess3 が通した字句に、bitint_builtins の要るものがあった
bool needs_bitint_builtins(Token *tok);

static inline Token *add_fmark(Token *tok) {
  return add_fmark2(tok, 1);
}

static inline Token *new_pmark(Token *tok) {
  Token *t = copy_token(tok);
  t->kind = TK_PMARK;
  t->len = 0;
  t->hash = 0;
  return t;
}

static inline void get_realpath(const char *path, char *buf) {
  if (!realpath(path, buf))
    error("failed to resolve realpath of %s: %s", path, strerror(errno));
}

static inline void push_macro_lock(Macro *m, Token *tok) {
  m->is_locked = true;
  m->stop_tok = tok;
  m->locked_next = locked_macros;
  locked_macros = m;
}

static inline void pop_macro_lock(Token *tok) {
  while (locked_macros && locked_macros->stop_tok == tok) {
    locked_macros->is_locked = false;
    locked_macros = locked_macros->locked_next;
  }
}

static inline void pop_macro_lock_until(Token *tok, Token *end) {
  for (; tok != end; tok = tok->next)
    pop_macro_lock(tok);
}

static inline Token *split_line(Token **rest, Token *tok) {
  return split_line2(rest, tok, NULL);
}

static inline Token *split_paren(Token **rest, Token *tok) {
  return split_paren2(rest, tok, NULL);
}

static inline Token *find_last_tok(Token *tok) {
  if (tok->kind == TK_EOF)
    internal_error();
  while (tok->next->kind != TK_EOF)
    tok = tok->next;
  return tok;
}

static inline Token *make_token(const char *str, Token *orig, Token *nxt) {
  Token *tok = tokenize_buf(str, orig, NULL);
  tok->at_bol = false;
  tok->next = nxt;
  return tok;
}

static inline Token *new_bool_int_token(bool b, Token *orig, Token *nxt) {
  return make_token(b ? "1" : "0", orig, nxt);
}

static inline Token *new_num_token(int64_t val, Token *orig, Token *nxt) {
  if (val < 0)
    internal_error();
  return make_token(arena_format(&cc1_arena, "%" PRIi64 "\n", val), orig, nxt);
}

static inline Token *to_pp_eval_int(Token *tok, int64_t val) {
  tok->kind = TK_INTMAX_NUM;
  tok->ival = val;
  return tok;
}

static inline bool get_cond_incl(CondIncl **cond) {
  if (cond_incl.cnt <= 0)
    return false;

  *cond = &cond_incl.data[cond_incl.cnt - 1];
  return true;
}

// 名前のマクロ。なければ NULL。ほとんどの名前はマクロでないので、大きな表（1 個 24 バイトで 1,024 個から）を見る前に、
// 1KB のビットの表で外す（ビットが 0 なら確かにない。#undef しても消さない。2026-12-23）
#define MACRO_FILTER_BITS 8192
extern TLS uint8_t macro_filter[MACRO_FILTER_BITS / 8];
static inline uint32_t macro_filter_bit(uint32_t hash) {
  return (hash ^ hash >> 13) & (MACRO_FILTER_BITS - 1);
}

static inline Macro *find_macro(Token *tok) {
  uint32_t hash = (uint32_t)tok_hash(tok), bit = macro_filter_bit(hash);
  if (!(macro_filter[bit >> 3] >> (bit & 7) & 1))
    return NULL;
  return hashmap_get2h(&macros, tok->loc, tok->len, hash);
}

static inline bool has_macro(Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected an identifier");
  return find_macro(tok);
}

static inline void newline_to_space(Token *tok) {
  if (tok->at_bol) {
    tok->at_bol = false;
    tok->has_space = true;
  }
}

static inline const char *search_include_paths(const char *filename, const char *dir) {
  return search_include_paths2(filename, dir, &(InclIdx){INCL_REL}, false);
}

static inline char *read_include_filename(Token *tok, const char **dir) {
  return read_filename(NULL, tok, dir);
}

static inline void finalize_tok2(Token *tok, Token *orig) {
  tok->display_file_no = orig->file->display_file_no;
  tok->display_line_no = orig->file->line_delta + orig->line_no + orig->display_line_no;
  tok->is_root = true;
}

static inline void undef_macro2(Token *tok) {
  hashmap_delete2(&macros, tok->loc, tok->len);
}
