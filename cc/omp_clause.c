// OpenMP: 節（private・reduction など）

#include "omp_int.h"

// 名前の並び（) まで）
static void omp_names(Token **rest, Token *tok, OmpVars *v, const char *op) {
  while (tok->kind != TK_RPAREN) {
    if (tok->kind != TK_IDENT)
      error_tok(tok, "OpenMP: expected a variable name");
    if (v->n == OMP_MAX_VARS)
      error_tok(tok, "OpenMP: too many variables");
    v->names[v->n] = tok;
    snprintf(v->op[v->n], sizeof v->op[0], "%s", op ? op : "");
    v->n++;
    tok = tok->next;
    if (tok->kind == TK_COMMA)
      tok = tok->next;
  }
  *rest = tok->next;
}

static void omp_var_list(Token **rest, Token *tok, OmpVars *v, const char *op) {
  omp_names(rest, skip_tk(tok, TK_LPAREN), v, op);
}

// 括弧の中の字句の文字（clause(…) の …）
static char *omp_paren_text(Token **rest, Token *tok) {
  tok = skip_tk(tok, TK_LPAREN);
  Token *end = tok;
  int depth = 0;
  for (; end->kind != TK_EOF && !(end->kind == TK_RPAREN && depth == 0); end = end->next) {
    if (end->kind == TK_LPAREN)
      depth++;
    else if (end->kind == TK_RPAREN)
      depth--;
  }
  char *s = omp_tok_text(tok, end);
  *rest = end->next;
  return s;
}

// reduction(op: a, b)
static void omp_clause_reduction(Token **rest, Token *tok, OmpClauses *c) {
  tok = skip_tk(tok->next, TK_LPAREN);
  char op[8] = "";
  if (equal(tok, "max") || equal(tok, "min"))
    snprintf(op, sizeof op, "%.*s", tok->len, tok->loc);
  else if (equal(tok, "+") || equal(tok, "-") || equal(tok, "*") || equal(tok, "&") || equal(tok, "|") ||
           equal(tok, "^") || equal(tok, "&&") || equal(tok, "||"))
    snprintf(op, sizeof op, "%.*s", tok->len, tok->loc);
  else
    error_tok(tok, "OpenMP: unsupported reduction operator");
  tok = skip_tk(tok->next, TK_COLON);
  omp_names(rest, tok, &c->red, op);
}

// schedule([modifier:] kind[, chunk])
static void omp_clause_schedule(Token **rest, Token *tok, OmpClauses *c) {
  tok = skip_tk(tok->next, TK_LPAREN);
  if (equal(tok, "monotonic") || equal(tok, "nonmonotonic")) {
    tok = skip_tk(tok->next, TK_COLON);
  }
  c->schedule = equal(tok, "dynamic") || equal(tok, "guided") ? 1 : 0;
  tok = tok->next;
  if (tok->kind == TK_COMMA) {
    Token *start = tok->next;
    Token *end = start;
    int depth = 0;
    for (; end->kind != TK_EOF && !(end->kind == TK_RPAREN && depth == 0); end = end->next) {
      if (end->kind == TK_LPAREN)
        depth++;
      else if (end->kind == TK_RPAREN)
        depth--;
    }
    c->chunk = omp_tok_text(start, end);
    tok = end;
  }
  *rest = skip_tk(tok, TK_RPAREN);
}

// map の項目の範囲 [lo:len]（tok は [ の次、e は map の ) ）。] の次を返す
static Token *omp_map_range(Token *tok, Token *e, char **lo, char **len) {
  Token *x = tok, *colon = NULL;
  for (int depth = 0; x != e && !(x->kind == TK_RBRACK && depth == 0); x = x->next) {
    if (x->kind == TK_LPAREN || x->kind == TK_LBRACK)
      depth++;
    else if (x->kind == TK_RPAREN || x->kind == TK_RBRACK)
      depth--;
    else if (x->kind == TK_COLON && depth == 0 && !colon)
      colon = x;
  }
  if (colon) {
    *lo = tok == colon ? "0" : omp_tok_text(tok, colon);
    *len = colon->next == x ? NULL : omp_tok_text(colon->next, x);
  }
  return x == e ? x : x->next;
}

// map([type:] a, p[lo:len])
static void omp_clause_map(Token **rest, Token *tok, OmpClauses *c) {
  Token *b = tok->next->next, *e = b, *colon = NULL;
  for (int depth = 0; e->kind != TK_EOF && !(e->kind == TK_RPAREN && depth == 0); e = e->next) {
    if (e->kind == TK_LPAREN || e->kind == TK_LBRACK)
      depth++;
    else if (e->kind == TK_RPAREN || e->kind == TK_RBRACK)
      depth--;
    else if (e->kind == TK_COLON && depth == 0 && !colon)
      colon = e;
  }
  for (Token *t = colon ? colon->next : b; t != e;) {
    if (t->kind == TK_COMMA) {
      t = t->next;
      continue;
    }
    if (t->kind != TK_IDENT)
      break;
    Token *name = t;
    char *lo = NULL, *len = NULL;
    t = t->next;
    if (t->kind == TK_LBRACK)
      t = omp_map_range(t->next, e, &lo, &len);
    if (c->nmap < OMP_MAX_VARS) {
      c->map_name[c->nmap] = name;
      c->map_lo[c->nmap] = lo;
      c->map_len[c->nmap++] = len;
    }
  }
  *rest = e->kind == TK_RPAREN ? e->next : e;
}

// 読み捨てる節か（括弧があれば、その中も）
static bool omp_is_ignored_clause(Token *tok) {
  static const char *const names[] = {
      "shared", "default", "collapse", "proc_bind", "ordered", "safelen", "simdlen", "aligned", "linear",
      // target の節: メモリは共有なので何もしない（2026-12-04）
      "map", "device", "is_device_ptr", "has_device_addr", "use_device_ptr", "use_device_addr", "defaultmap",
      "depend", "thread_limit", "num_teams", "dist_schedule", "allocate", "order", "bind",
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++)
    if (equal(tok, names[i]))
      return true;
  return false;
}

// 指示の行の残り（tok から行の終わりまで）の節を読む
void omp_clauses(Token *tok, OmpClauses *c) {
  while (tok->kind != TK_EOF && !tok->at_bol) {
    bool paren = tok->next->kind == TK_LPAREN;
    if (tok->kind == TK_COMMA) {
      tok = tok->next;
    } else if (equal(tok, "num_threads")) {
      c->num_threads = omp_paren_text(&tok, tok->next);
    } else if (tok->kind == TK_if || equal(tok, "if")) {
      c->if_expr = omp_paren_text(&tok, tok->next);
    } else if (equal(tok, "private") || equal(tok, "lastprivate")) {
      if (equal(tok, "lastprivate"))
        warn_tok(tok, "OpenMP: lastprivate is treated as private");
      omp_var_list(&tok, tok->next, &c->priv, NULL);
    } else if (equal(tok, "firstprivate")) {
      omp_var_list(&tok, tok->next, &c->firstpriv, NULL);
    } else if (equal(tok, "collapse") && paren && tok->next->next->loc[0] >= '1' && tok->next->next->loc[0] <= '9') {
      c->collapse = atoi(tok->next->next->loc);
      tok = skip_paren(tok->next->next);
    } else if (equal(tok, "copyin")) {
      error_tok(tok, "OpenMP: copyin is not supported");
    } else if (equal(tok, "reduction")) {
      omp_clause_reduction(&tok, tok, c);
    } else if (equal(tok, "schedule")) {
      omp_clause_schedule(&tok, tok, c);
    } else if (equal(tok, "map") && paren) {
      omp_clause_map(&tok, tok, c);
    } else if (omp_is_ignored_clause(tok)) {
      tok = paren ? skip_paren(tok->next->next) : tok->next;
    } else if (equal(tok, "nowait")) {
      c->nowait = true;
      tok = tok->next;
    } else {
      error_tok(tok, "OpenMP: unsupported clause");
    }
  }
}

const char omp_decls[] =
    "void __monocs_omp_parallel(void (*)(void **), void **, int, int);"
    "long long __monocs_omp_target(const unsigned *, unsigned, unsigned, unsigned, long long, long long, long long, void **, int,"
    " const char *);"
    "long long __monocs_omp_trip(long long, long long, long long, int);"
    "void __monocs_omp_loop_init(long long *, int, long long, long long);"
    "int __monocs_omp_loop_next(long long *, long long *, long long *);"
    "void __monocs_omp_loop_end(long long *, int);"
    "void __monocs_omp_barrier(void);"
    "int __monocs_omp_single(void);"
    "void __monocs_omp_lock(void);"
    "void __monocs_omp_unlock(void);"
    "void __monocs_omp_flush(void);"
    "int omp_get_thread_num(void);";

// reduction の始めの値（max・min・& は、元の値から始める。結果は同じ）
static void omp_red_init(OmpStr *s, const char *op, const char *v, const char *rp) {
  if (!strcmp(op, "*") || !strcmp(op, "&&"))
    omp_addf(s, " __typeof__(%s) %s = 1;", v, v);
  else if (!strcmp(op, "max") || !strcmp(op, "min") || !strcmp(op, "&"))
    omp_addf(s, " __typeof__(%s) %s = *%s;", v, v, rp);
  else
    omp_addf(s, " __typeof__(%s) %s = 0;", v, v);
}

static void omp_red_combine(OmpStr *s, const char *op, const char *v, const char *rp) {
  if (!strcmp(op, "max"))
    omp_addf(s, " if (%s > *%s) *%s = %s;", v, rp, rp, v);
  else if (!strcmp(op, "min"))
    omp_addf(s, " if (%s < *%s) *%s = %s;", v, rp, rp, v);
  else if (!strcmp(op, "-"))
    omp_addf(s, " *%s = *%s + %s;", rp, rp, v);
  else
    omp_addf(s, " *%s = *%s %s %s;", rp, rp, op, v);
}

// 節の private・firstprivate・reduction の、始め（out に。外側のブロックの前置き pre と、内側のブロックの
// 宣言 in に分ける）と終わり（post）の字句の文字
void omp_data_clauses(OmpClauses *c, int id, OmpStr *pre, OmpStr *in, OmpStr *post) {
  for (int i = 0; i < c->firstpriv.n; i++) {
    char *v = omp_name(c->firstpriv.names[i]);
    omp_addf(pre, " __typeof__(%s) __omp_fp%d_%s = %s;", v, id, v, v);
    omp_addf(in, " __typeof__(%s) %s = __omp_fp%d_%s;", v, v, id, v);
  }
  for (int i = 0; i < c->priv.n; i++) {
    char *v = omp_name(c->priv.names[i]);
    omp_addf(in, " __typeof__(%s) %s;", v, v);
  }
  if (c->red.n) {
    for (int i = 0; i < c->red.n; i++) {
      char *v = omp_name(c->red.names[i]);
      omp_addf(pre, " __typeof__(%s) *__omp_rp%d_%s = &%s;", v, id, v, v);
    }
    for (int i = 0; i < c->red.n; i++) {
      char *v = omp_name(c->red.names[i]);
      char rp[160];
      snprintf(rp, sizeof rp, "__omp_rp%d_%s", id, v);
      omp_red_init(in, c->red.op[i], v, rp);
    }
    omp_add(post, " __monocs_omp_lock();");
    for (int i = 0; i < c->red.n; i++) {
      char *v = omp_name(c->red.names[i]);
      char rp[160];
      snprintf(rp, sizeof rp, "__omp_rp%d_%s", id, v);
      omp_red_combine(post, c->red.op[i], v, rp);
    }
    omp_add(post, " __monocs_omp_unlock();");
  }
}
