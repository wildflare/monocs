// 前処理: #include・#embed

#include "pp_int.h"
#include <libgen.h>

static void format_path(char *buf, const char *p1, const char *p2) {
  if (PATH_MAX <= snprintf(buf, PATH_MAX, "%s/%s", p1, p2))
    internal_error();
}

const char *search_include_paths2(const char *filename, const char *dir,
                                         InclIdx *idx, bool noalloc) {
  if (filename[0] == '/') {
    *idx = INCL_ABS;
    return filename;
  }

  char pathbuf[PATH_MAX];

  if (*idx <= INCL_REL) {
    if (dir) {
      char *dir2 = strdup(dir);
      format_path(pathbuf, dirname(dir2), filename);
      free(dir2);

      if (file_exists(pathbuf)) {
        *idx = INCL_REL;
        return noalloc ? (void *)1 : arena_strdup(&cc1_arena, pathbuf);
      }

      for (int i = 0; i < iquote_paths.len; i++) {
        format_path(pathbuf, iquote_paths.data[i], filename);

        if (file_exists(pathbuf)) {
          *idx = INCL_REL;
          return noalloc ? (void *)1 : arena_strdup(&cc1_arena, pathbuf);
        }
      }
    }
    *idx = 0;
  }

  for (; *idx < include_paths.len; (*idx)++) {
    format_path(pathbuf, include_paths.data[*idx], filename);

    if (file_exists(pathbuf))
      return noalloc ? (void *)1 : arena_strdup(&cc1_arena, pathbuf);
  }
  return NULL;
}

char *read_filename(Token **rest, Token *tok, const char **dir) {
  // Pattern 3: #include FOO
  // In this case FOO must be macro-expanded to either
  // a single string token or a sequence of "<" ... ">".
  bool is_expanded = false;
  if (tok->kind == TK_IDENT) {
    tok = expand_tok(tok);
    is_expanded = true;
  }

  char *filename = NULL;
  if (tok->kind == TK_STR || tok->kind == TK_ASM_STR) {
    // Pattern 1: #include "foo.h"
    // A double-quoted filename for #include is a special kind of
    // token, and we don't want to interpret any escape sequences in it.
    // For example, "\f" in "C:\foo" is not a formfeed character but
    // just two non-control characters, backslash and f.
    // So we don't want to use token->str.
    filename = arena_copy_string(&cc1_arena, tok->loc + 1, tok->len - 2);
    *dir = (tok->origin ? tok->origin : tok)->file->name;
  } else if (tok->kind == TK_LANGLE) {
    // Pattern 2: #include <foo.h>
    // Reconstruct a filename from between "<" and ">".
    Token *start = tok;

    // Find closing ">".
    for (; tok->kind != TK_RANGLE; tok = tok->next)
      if (tok->kind == TK_EOF)
        error_tok(tok, "expected '>'");

    if (!is_expanded && start->file == tok->file && start->loc < tok->loc)
      filename = arena_copy_string(&cc1_arena, start->loc + 1, tok->loc - start->loc - 1);
    else
      filename = join_tokens(start->next, tok, false);
  }

  if (filename && *filename != '\0') {
    if (rest)
      *rest = tok->next;
    else
      skip_line(tok->next);
    return filename;
  }
  error_tok(tok, "expected a filename");
}

Token *include_file(Token *tok, const char *path, Token *filename_tok, InclIdx idx) {
  char realpathbuf[PATH_MAX];
  get_realpath(path, realpathbuf);

  if (hashmap_get(&pragma_once, realpathbuf))
    return tok;

  char *guard_name = hashmap_get(&include_guards, path);
  if (guard_name && hashmap_get(&macros, guard_name))
    return tok;

  Token *end = NULL;
  Token *start = tokenize_file(path, filename_tok, &end);
  start->file->incl_idx = idx;
  start->file->is_syshdr = filename_tok->file->is_syshdr || in_sysincl_path(idx);
  add_dep_file(path, start->file->is_syshdr);

  if (!end) {
    Token *t = add_fmark(start);
    if (t == start)
      return tok;
    t->next = tok;
    return t;
  }

  if (Is_hash(start) &&
      equal(start->next, "ifndef") &&
      start->next->next->kind == TK_IDENT &&
      equal(end, "endif"))
    start->next->is_incl_guard = end->is_incl_guard = true;

  end->next = tok;
  return add_fmark(start);
}

Token *embed_file(Token *cont, Token *tok, const char *path, Token *start) {
  if (path)
    deps_add(path);   // 埋め込んだファイルも、結果を決めるもの
  Token *limit_seq = NULL;
  Token *if_empty_seq = NULL;
  Token *prefix_seq = NULL;
  Token *suffix_seq = NULL;

  for (;;) {
    if (equal(tok, "limit"))
      tok = skip_paren(limit_seq = skip_tk(tok->next, TK_LPAREN));
    else if (equal(tok, "if_empty"))
      tok = skip_paren(if_empty_seq = skip_tk(tok->next, TK_LPAREN));
    else if (equal(tok, "prefix"))
      tok = skip_paren(prefix_seq = skip_tk(tok->next, TK_LPAREN));
    else if (equal(tok, "suffix"))
      tok = skip_paren(suffix_seq = skip_tk(tok->next, TK_LPAREN));
    else
      break;
  }
  Token *dummy;
  int64_t limit = 0;
  if (limit_seq)
    limit = eval_pp_const_expr(split_paren2(&dummy, limit_seq, NULL));

  if (!cont) {
    enum { EMBED_NOT_FOUND = 0, EMBED_FOUND = 1, EMBED_EMPTY = 2 };

    if (tok->kind != TK_EOF)
      return to_pp_eval_int(start, EMBED_NOT_FOUND);

    FILE *fp;
    if (!path || !(fp = fopen(path, "r")))
      return to_pp_eval_int(start, EMBED_NOT_FOUND);
    bool is_empty = !fread(&(char){0}, 1, sizeof(char), fp);
    fclose(fp);
    if (is_empty || (limit_seq && limit == 0))
      return to_pp_eval_int(start, EMBED_EMPTY);
    return to_pp_eval_int(start, EMBED_FOUND);
  }
  if (tok->kind != TK_EOF)
    error_tok(start, "unknown embed parameter");

  FILE *fp;
  if (!path || !(fp = fopen(path, "r")))
    error_tok(start, "%s: cannot open file: %s", path, strerror(errno));

  Token head = {0};
  Token *cur = &head;
  for (; !limit_seq || limit > 0; limit--) {
    unsigned char buf;
    if (!fread(&buf, 1, sizeof(buf), fp))
      break;

    if (cur != &head)
      cur = cur->next = make_token(",", start, NULL);

    cur = cur->next = new_num_token(buf, start, NULL);
  }
  fclose(fp);
  if (cur == &head) {
    if (if_empty_seq)
      return split_paren2(&dummy, if_empty_seq, cont);
    return cont;
  }
  if (prefix_seq)
    head.next = split_paren2(&dummy, prefix_seq, head.next);
  if (suffix_seq)
    cur->next = split_paren2(&dummy, suffix_seq, cont);
  else
    cur->next = cont;
  return head.next;
}
