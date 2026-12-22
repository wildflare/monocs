// 前処理: 指示の振り分け

#include "pp_int.h"

static Token *skip_cond_incl(Token *tok) {
  Token *start = tok;
  Token *last = NULL;
  int lvl = 0;
  for (; tok->kind != TK_EOF; last = tok, tok = tok->next) {
    if (Is_hash(tok)) {
      if ((equal(tok->next, "if") ||
           equal(tok->next, "ifdef") ||
           equal(tok->next, "ifndef"))) {
        lvl++;
        tok = tok->next;
        continue;
      }
      if (lvl && equal(tok->next, "endif")) {
        lvl--;
        tok = tok->next;
        continue;
      }
      if (lvl == 0 && (equal(tok->next, "endif") ||
                       equal(tok->next, "else") ||
                       equal(tok->next, "elif") ||
                       equal(tok->next, "elifdef") ||
                       equal(tok->next, "elifndef")))
        break;
    }
  }
  if (last) {
    tok->alloc_next = start->alloc_next;
    to_freelist(start, last);
  }
  return tok;
}

// Read #line arguments
static void read_line_marker(Token **rest, Token *tok) {
  Token *start = tok;
  tok = expand_tok(split_line(rest, tok));

  Node node = {.tok = start};
  convert_pp_number(tok, &node);
  if (node.ty->kind != TY_INT)
    error_tok(tok, "invalid line marker");

  start->file->line_delta = node.num.val - start->line_no - 1;

  tok = tok->next;
  if (tok->kind == TK_EOF)
    return;

  if (tok->kind != TK_STR && tok->kind != TK_ASM_STR)
    error_tok(tok, "filename expected");

  start->file->display_file_no = add_display_file(tok->str);
  *rest = add_fmark2(*rest, start->line_no + 1);
}

static void finalize_tok(Token *tok) {
  Token *orig;
  if (tok->origin) {
    orig = tok->origin;
    orig->is_root = true;
  } else {
    orig = tok;
  }
  finalize_tok2(tok, orig);
}

void preprocess2(Token *tok, Token **cur) {
  Macro *start_m = locked_macros;

  for (; tok->kind != TK_EOF; pop_macro_lock(tok)) {
    if (tok->kind == TK_IDENT && !tok->dont_expand) {
      Macro *m = hashmap_get2h(&macros, tok->loc, tok->len, tok_hash(tok));
      if (m && expand_macro(&tok, tok, m, true))
        continue;
    }

    if (Is_hash(tok) && !locked_macros) {
      tok = directives(cur, tok, true);
      continue;
    }

    finalize_tok(tok);

    (*cur) = (*cur)->next = tok;
    tok = tok->next;
  }
  (*cur)->next = tok;

  CondIncl *cond;
  if (get_cond_incl(&cond))
    error_tok(cond->tok, "unterminated conditional directive");

  if (start_m != locked_macros)
    internal_error();
}

static Token *pass_line(Token **cur, Token *tok) {
  Token *start = tok;
  tok = get_line(cur, start);

  for (Token *t = start; t != tok; t = t->next)
    finalize_tok(t);

  return tok;
}

// #pragma omp の行のマクロを展開する（OpenMP の決まり。num_threads(N)・map(to: p[0:N]) など）。omp の後ろを置き換える
static void omp_expand_line(Token *omp) {
  Token *rest;
  Token *line = copy_line(&rest, omp->next);
  Token head = {0}, *cur = &head;
  Macro *start_m = locked_macros;
  for (Token *t = line; t->kind != TK_EOF; pop_macro_lock(t)) {
    if (t->kind == TK_IDENT && !t->dont_expand) {
      Macro *m = hashmap_get2h(&macros, t->loc, t->len, tok_hash(t));
      if (m && expand_macro(&t, t, m, false))
        continue;
    }
    cur = cur->next = t;
    t = t->next;
  }
  if (start_m != locked_macros)
    internal_error();
  for (Token *t = head.next; t; t = t->next)
    t->at_bol = false;
  cur->next = rest;
  omp->next = head.next ? head.next : rest;
}

// #include・#include_next（next が真）
static Token *include_directive(Token *tok, bool next) {
  Token *file_tok = tok->next;
  const char *dir = NULL;
  char *filename = read_include_filename(split_line(&tok, file_tok), &dir);

  InclIdx idx = next ? file_tok->file->incl_idx + 1 : INCL_REL;
  const char *path = search_include_paths2(filename, dir, &idx, false);
  if (ignore_missing_dep(path, filename, file_tok))
    return tok;
  return include_file(tok, path, file_tok, idx);
}

static Token *embed_directive(Token *tok) {
  Token *file_tok = tok->next;
  Token *cont;
  const char *dir = NULL;
  char *filename = read_filename(&tok, split_line(&cont, file_tok), &dir);
  const char *path = search_include_paths(filename, dir);
  if (ignore_missing_dep(path, filename, file_tok))
    return cont;
  return embed_file(cont, tok, path, file_tok);
}

// #if・#ifdef・#ifndef の後: 条件が偽なら、対応する #else などまで飛ばす
static Token *begin_cond(Token *cond_tok, Token *body, bool active) {
  push_cond_incl(cond_tok, active);
  return active ? body : skip_cond_incl(body);
}

// #elif・#elifdef・#elifndef・#else の始め: 対応する #if の記録
static CondIncl *next_branch(Token *start, const char *name) {
  CondIncl *cond;
  if (!get_cond_incl(&cond) || cond->is_else)
    error_tok(start, "stray #%s", name);
  cond->tok->is_incl_guard = false;
  return cond;
}

// #elifdef・#elifndef（want は名前が定義されているべきか）
static Token *elifdef_directive(Token *start, Token *tok, const char *name, bool want) {
  CondIncl *cond = next_branch(start, name);
  if (!cond->been_active && has_macro(tok->next) == want) {
    cond->been_active = true;
    return skip_line(tok->next->next);
  }
  return skip_cond_incl(tok);
}

static Token *endif_directive(Token *start, Token *tok) {
  CondIncl *cond;
  if (!get_cond_incl(&cond))
    error_tok(start, "stray #endif");

  if (tok->is_incl_guard && cond->tok->is_incl_guard && tok->file == cond->tok->file) {
    Token *name_tok = cond->tok->next;
    char *guard_name = arena_copy_string(&pp_arena, name_tok->loc, name_tok->len);
    hashmap_put(&include_guards, tok->file->name, guard_name);
  }

  cond_incl.cnt--;
  return skip_line(tok->next);
}

// 条件の指示（#if から #endif まで）。違えば NULL
static Token *cond_directive(Token *start, Token *tok) {
  if (equal(tok, "if")) {
    bool active = eval_pp_const_expr(split_line(&tok, tok->next));
    return begin_cond(start, tok, active);
  }
  if (equal(tok, "ifdef") || equal(tok, "ifndef")) {
    bool active = has_macro(tok->next) == equal(tok, "ifdef");
    return begin_cond(tok, skip_line(tok->next->next), active);
  }
  if (equal(tok, "elif")) {
    CondIncl *cond = next_branch(start, "elif");
    if (!cond->been_active && eval_pp_const_expr(split_line(&tok, tok->next))) {
      cond->been_active = true;
      return tok;
    }
    return skip_cond_incl(tok);
  }
  if (equal(tok, "elifdef"))
    return elifdef_directive(start, tok, "elifdef", true);
  if (equal(tok, "elifndef"))
    return elifdef_directive(start, tok, "elifndef", false);
  if (equal(tok, "else")) {
    CondIncl *cond = next_branch(start, "else");
    cond->is_else = true;
    tok = skip_line(tok->next);
    return cond->been_active ? skip_cond_incl(tok) : tok;
  }
  if (equal(tok, "endif"))
    return endif_directive(start, tok);
  return NULL;
}

static Token *pragma_directive(Token **cur, Token *start, Token *tok) {
  if (equal(tok->next, "once")) {
    char realpathbuf[PATH_MAX];
    get_realpath(tok->file->name, realpathbuf);

    hashmap_put(&pragma_once, arena_strdup(&cc1_arena, realpathbuf), (void *)1);
    return skip_line(tok->next->next);
  }
  if (equal(tok->next, "omp") && opt_openmp)
    omp_expand_line(tok->next);
  return pass_line(cur, start);
}

Token *directives(Token **cur, Token *start, bool is_root) {
  Token *tok = start->next;

  if (equal(tok, "embed"))
    return embed_directive(tok);
  if (equal(tok, "include"))
    return include_directive(tok, false);
  if (equal(tok, "include_next"))
    return include_directive(tok, true);

  if (equal(tok, "define")) {
    read_macro_definition(&tok, tok->next);
    return tok;
  }

  if (equal(tok, "def")) {
    read_macro_definition2(&tok, tok->next);
    return tok;
  }

  if (equal(tok, "undef")) {
    tok = tok->next;
    if (tok->kind != TK_IDENT)
      error_tok(tok, "macro name must be an identifier");
    undef_macro2(tok);
    return skip_line(tok->next);
  }

  Token *cond_rest = cond_directive(start, tok);
  if (cond_rest)
    return cond_rest;

  if (equal(tok, "line")) {
    read_line_marker(&tok, tok->next);
    return tok;
  }

  if (tok->kind == TK_PP_NUM && !opt_cc1_asm_pp) {
    read_line_marker(&tok, tok);
    return tok;
  }

  if (equal(tok, "error"))
    error_tok(tok, "error");

  if (equal(tok, "warning")) {
    warn_tok(tok, "warning");
    do {
      tok = tok->next;
    } while (!tok->at_bol);
    return tok;
  }

  if (is_root && equal(tok, "pragma"))
    return pragma_directive(cur, start, tok);
  if (is_root && opt_cc1_asm_pp)
    return pass_line(cur, start);

  // `#`-only line is legal. It's called a null directive.
  if (tok->at_bol)
    return tok;

  error_tok(tok, "invalid preprocessor directive");
}
