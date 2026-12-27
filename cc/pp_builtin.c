// 前処理: 組み込みのマクロ（__FILE__・__DATE__・__has_include など）

#include "pp_int.h"
#include <sys/stat.h>
#include <time.h>

static Token *file_macro(Token *start) {
  Token *tok = start;
  if (tok->origin)
    tok = tok->origin;

  const char *name = display_files.data[tok->file->display_file_no];
  return make_token(quote_string(name), start, start->next);
}

static Token *line_macro(Token *start) {
  Token *tok = start;
  if (tok->origin)
    tok = tok->origin;
  int64_t val = tok->line_no;
  val += tok->display_line_no;
  val += tok->file->line_delta;
  return new_num_token(val, tok, start->next);
}

// __COUNTER__、__DATE__、__TIME__、__TIMESTAMP__ の状態（preprocess_reset で初期化する）
TLS uint32_t counter_val;
TLS char *date_str;
TLS char *time_str;
TLS const char *timestamp_str;

// __COUNTER__ is expanded to serial values starting from 0.
static Token *counter_macro(Token *start) {
  uint32_t i = counter_val++;
  if (i > 2147483648)
    error_tok(start, "__COUNTER__ exceeded 2147483648");
  return new_num_token(i, start, start->next);
}

// __DATE__ is expanded to the current date, e.g. "May 17 2020".
static Token *date_macro(Token *start) {
  deps_mark_volatile();
  char *str = date_str;
  if (!str) {
    if (!cur_time)
      cur_time = localtime(&(time_t){time(NULL)});

    static const char mon[][4] = {
      "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    };
    str = date_str = arena_format(&cc1_arena, "\"%s %2d %d\"", mon[cur_time->tm_mon],
                                  cur_time->tm_mday, cur_time->tm_year + 1900);
  }
  return make_token(str, start, start->next);
}

// __TIME__ is expanded to the current time, e.g. "13:34:03".
static Token *time_macro(Token *start) {
  deps_mark_volatile();
  char *str = time_str;
  if (!str) {
    if (!cur_time)
      cur_time = localtime(&(time_t){time(NULL)});

    str = time_str = arena_format(&cc1_arena, "\"%02d:%02d:%02d\"", cur_time->tm_hour,
                                  cur_time->tm_min, cur_time->tm_sec);
  }
  return make_token(str, start, start->next);
}

// __TIMESTAMP__ is expanded to a string describing the last
// modification time of the current file. E.g.
// "Fri Jul 24 01:32:50 2020"
static Token *timestamp_macro(Token *start) {
  deps_mark_volatile();
  const char *str = timestamp_str;
  TLS static char buf[30];
  if (!str) {
    struct stat st;
    if (stat(start->file->name, &st) != 0) {
      str = "\"??? ??? ?? ??:??:?? ????\"";
    } else {
      ctime_r(&st.st_mtime, &buf[1]);
      buf[0] = buf[25] = '\"';
      buf[26] = '\0';
      str = buf;
    }
    timestamp_str = str;
  }
  return make_token(str, start, start->next);
}

static Token *base_file_macro(Token *start) {
  if (!base_file_str)
    base_file_str = quote_string(base_file);
  return make_token(base_file_str, start, start->next);
}

Token *pragma_macro(Token *start) {
  Token *tok = start->next;
  Token *str_tok = NULL;

  for (int progress = 0;;) {
    if (tok->kind == TK_EOF)
      error_tok(start, "unterminated _Pragma sequence");

    pop_macro_lock(tok);

    if (tok->kind == TK_IDENT && !tok->dont_expand) {
      Macro *m = find_macro(tok);
      if (m && expand_macro(&tok, tok, m, false))
        continue;
    }

    switch (progress++) {
    case 0: {
      tok = skip_tk(tok, TK_LPAREN);
      continue;
    }
    case 1:
      if (tok->kind != TK_STR && tok->kind != TK_ASM_STR)
        error_tok(tok, "expected string literal");
      str_tok = tok;
      tok = tok->next;
      continue;
    case 2: {
      tok = skip_tk(tok, TK_RPAREN);
      tok->at_bol = true;
    }
    }
    break;
  }
  char *buf = arena_format(&cc1_arena, "#pragma %s", str_tok->str);

  Token *end;
  Token *hash = tokenize_buf(buf, start, &end);
  hash->at_bol = true;
  end->next = tok;
  return hash;
}

static Token *has_include_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);

  const char *dir = NULL;
  char *filename = read_include_filename(split_paren(&tok, tok), &dir);
  bool found = search_include_paths2(filename, dir, &(InclIdx){INCL_REL}, true);

  pop_macro_lock_until(start, tok);
  return new_bool_int_token(found, start, tok);
}

static Token *has_include_next_macro(Token *start) {
  Token *file_tok = skip_tk(start->next, TK_LPAREN);
  InclIdx idx = file_tok->file->incl_idx + 1;
  const char *dir = NULL;
  Token *end;
  char *filename = read_include_filename(split_paren(&end, file_tok), &dir);
  bool found = search_include_paths2(filename, dir, &idx, true);

  pop_macro_lock_until(start, end);
  return new_bool_int_token(found, start, end);
}

static Token *has_embed_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);
  Token *end;

  const char *dir = NULL;
  char *filename = read_filename(&tok, split_paren(&end, tok), &dir);
  const char *path = search_include_paths(filename, dir);
  Token *tok2 = embed_file(NULL, tok, path, start->next->next);

  pop_macro_lock_until(start, end);
  tok2->next = end;
  return tok2;
}

static Token *has_attribute_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);

  bool val = is_supported_attr(tok);

  tok = skip_tk(tok->next, TK_RPAREN);
  pop_macro_lock_until(start, tok);
  return new_bool_int_token(val, start, tok);
}

static Token *has_c_attribute_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);

  const char *str = supported_c_attr(&tok, tok);

  tok = skip_tk(tok->next, TK_RPAREN);
  pop_macro_lock_until(start, tok);
  return make_token(str ? str : "0", start, tok);
}

static Token *has_builtin_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);

  bool has_it = equal(tok, "__builtin_alloca") ||
                equal(tok, "__builtin_bswap16") ||
                equal(tok, "__builtin_bswap32") ||
                equal(tok, "__builtin_bswap64") ||
                equal(tok, "__builtin_clz") ||
                equal(tok, "__builtin_clzl") ||
                equal(tok, "__builtin_clzll") ||
                equal(tok, "__builtin_ctz") ||
                equal(tok, "__builtin_ctzl") ||
                equal(tok, "__builtin_ctzll") ||
                equal(tok, "__builtin_constant_p") ||
                equal(tok, "__builtin_expect") ||
                equal(tok, "__builtin_expect_with_probability") ||
                equal(tok, "__builtin_extract_return_addr") ||
                equal(tok, "__builtin_frame_address") ||
                equal(tok, "__builtin_offsetof") ||
                equal(tok, "__builtin_add_overflow") ||
                equal(tok, "__builtin_sub_overflow") ||
                equal(tok, "__builtin_mul_overflow") ||
                equal(tok, "__builtin_return_address") ||
                equal(tok, "__builtin_types_compatible_p") ||
                equal(tok, "__builtin_unreachable") ||
                equal(tok, "__builtin_c23_va_start") ||
                equal(tok, "__builtin_va_start") ||
                equal(tok, "__builtin_va_copy") ||
                equal(tok, "__builtin_va_end") ||
                equal(tok, "__builtin_va_arg");

  tok = skip_tk(tok->next, TK_RPAREN);
  pop_macro_lock_until(start, tok);
  return new_bool_int_token(has_it, start, tok);
}

static Token *has_extension_macro(Token *start) {
  Token *tok = skip_tk(start->next, TK_LPAREN);

  // Check clang/include/clang/Basic/Features.def, gcc/c/c-objc-common.cc
  bool has_it = equal(tok, "c_alignas") ||
                equal(tok, "c_alignof") ||
                equal(tok, "c_atomic") ||
                equal(tok, "c_generic_selections") ||
                equal(tok, "c_static_assert") ||
                equal(tok, "c_thread_local") ||
                equal(tok, "cxx_binary_literals") ||
                equal(tok, "c_fixed_enum") ||
                equal(tok, "c_countof") ||
                equal(tok, "gnu_asm") ||
                equal(tok, "gnu_asm_goto_with_outputs") ||
                equal(tok, "gnu_asm_goto_with_outputs_full");

  tok = skip_tk(tok->next, TK_RPAREN);
  pop_macro_lock_until(start, tok);
  return new_bool_int_token(has_it, start, tok);
}

void init_macros(void) {
#if defined(SLIMCC_LIBRARY)
  hashmap_reserve(&macros, 1024);   // 組み込みだけで数百個。大きくしながら作り直さない
#endif
  define_macro("__slimcc__", "1");

  define_macro("__STDC_EMBED_EMPTY__", "2");
  define_macro("__STDC_EMBED_FOUND__", "1");
  define_macro("__STDC_EMBED_NOT_FOUND__", "0");
  define_macro("__STDC_HOSTED__", "1");
  define_macro("__STDC__", "1");

  define_macro("__C99_MACRO_WITH_VA_ARGS", "1");
  define_macro("__USER_LABEL_PREFIX__", "");

  define_macro("__unix", "1");
  define_macro("__unix__", "1");

  define_macro("__BYTE_ORDER__", "1234");
  define_macro("__ORDER_BIG_ENDIAN__", "4321");
  define_macro("__ORDER_LITTLE_ENDIAN__", "1234");

  define_macro("__CHAR_BIT__", "8");
  define_macro("__BITINT_MAXWIDTH__", "65535");

  // AArch64（ARMv8.0-A）。値は Pi 5 の GCC 14（-mcpu=cortex-a53）の定義に合わせる。
  // 出典: Arm C Language Extensions（ACLE）6.4 節「Architecture and CPU names」ほか。
  // slimcc-a64 が対応していない機能を表すマクロ（__ARM_NEON、__ARM_FP16_* など）は定義しない。
  define_macro("__aarch64__", "1");
  define_macro("__AARCH64EL__", "1");
  define_macro("__AARCH64_CMODEL_SMALL__", "1");
  define_macro("__ARM_64BIT_STATE", "1");
  define_macro("__ARM_ARCH", "8");
  define_macro("__ARM_ARCH_8A", "1");
  define_macro("__ARM_ARCH_ISA_A64", "1");
  define_macro("__ARM_ARCH_PROFILE", "65");
  define_macro("__ARM_PCS_AAPCS64", "1");
  define_macro("__ARM_FP", "14");
  define_macro("__ARM_SIZEOF_MINIMAL_ENUM", "4");
  define_macro("__ARM_SIZEOF_WCHAR_T", "4");
  define_macro("__ARM_ALIGN_MAX_PWR", "28");
  define_macro("__ARM_ALIGN_MAX_STACK_PWR", "16");

  add_builtin("__DATE__", date_macro, true);
  add_builtin("__TIME__", time_macro, true);
  add_builtin("__FILE__", file_macro, true);
  add_builtin("__LINE__", line_macro, true);
  add_builtin("__COUNTER__", counter_macro, true);
  add_builtin("__TIMESTAMP__", timestamp_macro, true);
  add_builtin("__BASE_FILE__", base_file_macro, true);

  add_builtin("_Pragma", pragma_macro, false);

  add_builtin("__has_attribute", has_attribute_macro, true);
  add_builtin("__has_c_attribute", has_c_attribute_macro, true);
  add_builtin("__has_builtin", has_builtin_macro, true);
  add_builtin("__has_extension", has_extension_macro, true);
  add_builtin("__has_include", has_include_macro, true);
  add_builtin("__has_include_next", has_include_next_macro, true);
  add_builtin("__has_embed", has_embed_macro, true);
}

void dump_defines(FILE *out) {
  for (int32_t i = 0; i < macros.capacity; i++) {
    HashEntry *ent = &macros.buckets[i];
    if (!ent->key || ent->key == TOMBSTONE)
      continue;

    Macro *m = ent->val;
    if (m->handler)
      continue;

    fprintf(out, "#define %.*s", ent->keylen, ent->key);
    if (!m->is_objlike) {
      fprintf(out, "(");
      for (Token *t = m->params; t; t = t->next) {
        if (t != m->params)
          fprintf(out, ",");
        if (equal(t, "__VA_ARGS__"))
          break;
        fprintf(out, "%.*s", t->len, t->loc);
      }
      fprintf(out, m->has_va_arg ? "...)" : ")");
    }
    for (Token *t = m->body; t; t = t->next) {
      if (t->has_space || t == m->body)
        fprintf(out, " ");
      fprintf(out, "%.*s", t->len, t->loc);
    }
    fprintf(out, "\n");
  }
}
