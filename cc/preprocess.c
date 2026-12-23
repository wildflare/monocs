// 前処理の始めと終わり、構文解析に渡す前の仕上げ、-E の出力（中の構成は pp_int.h）

#include "pp_int.h"

static void include_files_cli(StringArray *arr, Token **cur) {
  for (int i = 0; i < arr->len; i++) {
    const char *path = search_include_paths(arr->data[i], ".");
    if (ignore_missing_dep(path, arr->data[i], NULL))
      continue;

    add_dep_file(path, false);
    preprocess2(add_fmark(tokenize_file(path, NULL, NULL)), cur);
  }
}

// 何度もコンパイルするとき（libslimcc.c）に、前回の状態を消す
void preprocess_reset(void) {
  free(attr_map.buckets);
  attr_map = (HashMap){0};
  free(macros.buckets);
  macros = (HashMap){0};
  memset(macro_filter, 0, sizeof(macro_filter));
  free(pragma_once.buckets);
  pragma_once = (HashMap){0};
  free(include_guards.buckets);
  include_guards = (HashMap){0};
  free(cond_incl.data);
  cond_incl.data = NULL;
  cond_incl.cnt = cond_incl.capacity = 0;
  locked_macros = NULL;
  last_alloc_tok = NULL;
  tok_freelist = NULL;
#if defined(SLIMCC_LIBRARY)
  tok_pool = tok_pool_end = NULL;
#endif
  base_file = NULL;
  base_file_str = NULL;
  counter_val = 0;
  date_str = NULL;
  time_str = NULL;
  timestamp_str = NULL;
  cur_time = NULL;
}

Token *preprocess(const char *file, StringArray *incls, StringArray *imacros) {
  ty_eval_int = ty_intmax_t;

  base_file = file;
  add_dep_file(file, false);

  Token head = {0};
  Token *cur = &head;

  include_files_cli(imacros, &cur);
  cur = &head;

  include_files_cli(incls, &cur);

  preprocess2(add_fmark(tokenize_main_file(file)), &cur);

  cur = cur->next;
  cur->is_root = true;

  return head.next;
}

// _BitInt（と __int128）の計算・変換の関数（bitint_builtins）が要る字句か。_BitInt の型ができるのは、型の名前・
// wb の付いた定数・mode(TI) と、あふれの確かめ（中で _BitInt の計算を使う）。キーワードはまだ TK_IDENT
// （preprocess3 が決める）。試験は test-a64/bitint_use.sh
bool needs_bitint_builtins(Token *tok) {
  static const char *const names[] = {"_BitInt", "__int128", "__int128_t", "__uint128_t", "TI", "__TI__",
                                      "__builtin_add_overflow", "__builtin_sub_overflow", "__builtin_mul_overflow"};
  if (tok->kind == TK_PP_NUM)
    return memchr(tok->loc, 'w', tok->len) || memchr(tok->loc, 'W', tok->len);
  // 名前の長さはどれも 2・6〜8・10・11・22（字句ごとに調べるので、先に長さで外す）
  if (tok->len > 22 || !((1 << tok->len) & (1 << 2 | 1 << 6 | 1 << 7 | 1 << 8 | 1 << 10 | 1 << 11 | 1 << 22)))
    return false;
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
    if (equal(tok, names[i]))
      return true;
  return false;
}

// 頭に置く字句: va_list の宣言と、要るなら bitint_builtins
static Token *prepend_builtins(Token *tok) {
  Token *cur;
  // AAPCS64 の va_list（Procedure Call Standard for the Arm 64-bit Architecture、
  // 「Appendix: Variable argument lists」）。x86-64 と違い、配列ではなく構造体
  Token *head = tokenize(new_file("slimcc_builtins", "typedef struct __va_list {"
                                                     "  void *__stack;"
                                                     "  void *__gr_top;"
                                                     "  void *__vr_top;"
                                                     "  int __gr_offs;"
                                                     "  int __vr_offs;"
                                                     "} __builtin_va_list;"
                                                     "typedef __int128 __int128_t;"
                                                     "typedef unsigned __int128 __uint128_t;"),
                         NULL, &cur);

  // 使うときだけ読む（前はいつもコンパイルして、使わなければ捨てていた。空のファイルのコンパイルの 9 割がこれだった。
  // 2026-12-22）
  const char *path = need_bitint ? search_include_paths("bitint_builtins", NULL) : NULL;
  if (path) {
    Token *end;
    cur->next = tokenize_file(path, NULL, &end);
  }
  for (Token *t = head; t; t = t->next)
    finalize_tok2(t, t);
  head = preprocess3(head, &cur);
  cur->next = tok;
  return head;
}

// bitint_builtins が要るかは preprocess3 が字句をたどるついでに調べる（need_bitint）。前はそのためだけに全部の字句を
// もう一度たどり、キャッシュから追い出されたものを読み直していた（L2 のミスの 9%。2026-12-23）
Token *prepare_parse(Token *tok) {
  need_bitint = false;
  Token *last;

#if !EAGER_FREE
  if (!(free_alloc = check_mem_usage()))
    return prepend_builtins(preprocess3(tok, &last));
#endif

  Token *t = tok;
  for (t = last_alloc_tok; t;) {
    Token *tmp = t;
    t = t->alloc_next;

    if (!tmp->is_root)
      free(tmp);
  }

  tok = prepend_builtins(preprocess3(tok, &last));

  for (t = tok_freelist; t;) {
    Token *tmp = t;
    t = t->next;
    free(tmp);
  }

  free(macros.buckets);
  free(pragma_once.buckets);
  free(include_guards.buckets);
  free(cond_incl.data);
  // 何度もコンパイルするとき（libslimcc.c）のために空にしておく
  macros = (HashMap){0};
  pragma_once = (HashMap){0};
  include_guards = (HashMap){0};
  cond_incl.data = NULL;
  cond_incl.cnt = cond_incl.capacity = 0;
  return tok;
}

static void print_linemarker(FILE *out, Token *tok) {
  const char *name = display_files.data[tok->display_file_no];
  if (!strcmp(name, "-"))
    name = "<stdin>";
  fprintf(out, "# %d \"%s\"\n", tok->display_line_no, name);
}

// 前処理の結果をテキストにする（-E と、.S を内蔵アセンブラにかけるとき）
void print_tokens(Token *tok, FILE *out) {
  if (opt_P) {
    tok->at_bol = false;
    for (; tok->kind != TK_EOF; tok = tok->next) {
      if (tok->at_bol)
        fputc('\n', out);
      if (tok->has_space)
        fputc(' ', out);
      fprintf(out, "%.*s", tok->len, tok->loc);
    }
    fputc('\n', out);
    return;
  }

  int line = 0;
  int file_no = -1;
  bool after_tok = false;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_FMARK) {
      if (tok->display_file_no == tok->next->display_file_no && tok->next->kind != TK_EOF)
        continue;
      if (after_tok)
        fputc('\n', out);
      print_linemarker(out, tok);
      file_no = tok->display_file_no;
      after_tok = false;
      continue;
    }

    if (file_no != tok->display_file_no) {
      if (after_tok)
        fputc('\n', out);
      print_linemarker(out, tok);
      file_no = tok->display_file_no;
      line = tok->display_line_no;

    } else if (tok->at_bol) {
      if (after_tok) {
        fputc('\n', out);
        line++;
      }
      int diff = tok->display_line_no - line;
      if (diff) {
        if (diff > 0 && diff <= 8)
          fprintf(out, "%.*s", diff, "\n\n\n\n\n\n\n\n");
        else
          print_linemarker(out, tok);

        line = tok->display_line_no;
      }
    }

    if (tok->has_space)
      fputc(' ', out);

    fprintf(out, "%.*s", tok->len, tok->loc);
    after_tok = true;
  }
  fputc('\n', out);
}
