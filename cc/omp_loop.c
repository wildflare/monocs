// OpenMP: #pragma omp for の繰り返しを書き換える

#include "omp_int.h"

// tok からの、括弧の外の最初の ;
static Token *omp_find_semi(Token *loop, Token *tok) {
  for (int depth = 0; !(tok->kind == TK_SEMI && depth == 0); tok = tok->next) {
    if (tok->kind == TK_EOF)
      error_tok(loop, "OpenMP: bad for loop");
    if (tok->kind == TK_LPAREN)
      depth++;
    else if (tok->kind == TK_RPAREN)
      depth--;
  }
  return tok;
}

static bool omp_is_var(Token *tok, Token *var) {
  return tok->kind == TK_IDENT && equal_tok(tok, var);
}

// 初めの式 [型] VAR = LB（lp から semi まで）。VAR を返し、*assign に = を入れる
static Token *omp_loop_var(Token *lp, Token *semi1, Token **assign_out) {
  Token *assign = lp;
  while (assign != semi1 && !equal(assign, "="))
    assign = assign->next;
  if (assign == semi1 || assign == lp)
    error_tok(lp, "OpenMP: the loop must start with VAR = expression");
  Token *var = lp;
  while (var->next != assign)
    var = var->next;
  if (var->kind != TK_IDENT)
    error_tok(var, "OpenMP: expected the loop variable");
  *assign_out = assign;
  return var;
}

// 条件 VAR op UB か UB op VAR（ct から semi まで）。op の番号（0 <、1 <=、2 >、3 >=、4 !=）を返す
static int omp_loop_cond(Token *ct, Token *semi, Token *var, char **ub) {
  bool var_first = omp_is_var(ct, var);
  Token *optok = ct;
  if (var_first) {
    optok = ct->next;
    *ub = omp_tok_text(optok->next, semi);
  } else {
    for (int depth = 0; optok != semi; optok = optok->next) {
      if (optok->kind == TK_LPAREN)
        depth++;
      else if (optok->kind == TK_RPAREN)
        depth--;
      else if (depth == 0 && optok->next != semi && omp_is_var(optok->next, var) && optok->next->next == semi)
        break;
    }
    if (optok == semi)
      error_tok(ct, "OpenMP: the loop condition must compare the loop variable");
    *ub = omp_tok_text(ct, optok);
  }
  static const char *const ops[] = {"<", "<=", ">", ">=", "!="};
  static const int flip[] = {2, 3, 0, 1, 4};   // a < i は i > a
  for (int i = 0; i < 5; i++)
    if (equal(optok, ops[i]))
      return var_first ? i : flip[i];
  error_tok(optok, "OpenMP: the loop condition must be < <= > >= or !=");
}

// 増やす式 VAR++ ++VAR VAR-- --VAR VAR += E VAR -= E VAR = VAR + E VAR = VAR - E VAR = E + VAR。1 回に足す量の式を返す
static char *omp_loop_step(Token *it, Token *var) {
  Token *rparen = it;
  for (int depth = 0;; rparen = rparen->next) {
    if (rparen->kind == TK_LPAREN)
      depth++;
    else if (rparen->kind == TK_RPAREN && depth-- == 0)
      break;
  }
  char *step = NULL;
  if (omp_is_var(it, var) && (equal(it->next, "++") || equal(it->next, "--")) &&
      it->next->next == rparen)
    step = equal(it->next, "++") ? "1" : "-1";
  else if ((equal(it, "++") || equal(it, "--")) && omp_is_var(it->next, var) &&
           it->next->next == rparen)
    step = equal(it, "++") ? "1" : "-1";
  else if (omp_is_var(it, var) && (equal(it->next, "+=") || equal(it->next, "-="))) {
    char *e = omp_tok_text(it->next->next, rparen);
    step = arena_format(&ast_arena, equal(it->next, "+=") ? "(%s)" : "-(%s)", e);
  } else if (omp_is_var(it, var) && equal(it->next, "=")) {
    Token *r = it->next->next;
    if (omp_is_var(r, var) && (equal(r->next, "+") || equal(r->next, "-"))) {
      char *e = omp_tok_text(r->next->next, rparen);
      step = arena_format(&ast_arena, equal(r->next, "+") ? "(%s)" : "-(%s)", e);
    } else {
      // VAR = E + VAR
      Token *plus = r;
      while (plus != rparen && !(equal(plus, "+") && omp_is_var(plus->next, var) &&
                                 plus->next->next == rparen))
        plus = plus->next;
      if (plus != rparen)
        step = arena_format(&ast_arena, "(%s)", omp_tok_text(r, plus));
    }
  }
  if (!step)
    error_tok(it, "OpenMP: the loop increment must be ++, --, += or -= of the loop variable");
  return step;
}

// for (INIT; COND; INC) BODY の字句を、受け持ちの範囲だけを回す形にして b に足す（BODY は元の字句）。
// tok は for。*rest は文の次
void omp_for_loop(OmpBuild *b, Token **rest, Token *tok, OmpClauses *c, bool in_parallel_for) {
  int id = ++omp_counter;
  if (tok->kind != TK_for)
    error_tok(tok, "OpenMP: expected a for loop");
  Token *lp = skip_tk(tok->next, TK_LPAREN);
  Token *rp = skip_paren(lp);            // ) の次
  Token *semi1 = omp_find_semi(tok, lp);
  Token *semi2 = omp_find_semi(tok, semi1->next);
  Token *assign;
  Token *var = omp_loop_var(lp, semi1, &assign);
  bool decl = var != lp;        // for (int i = …)
  char *vname = omp_name(var);
  char *type_text = decl ? omp_tok_text(lp, var) : NULL;
  char *lb = omp_tok_text(assign->next, semi1);
  char *ub;
  int op = omp_loop_cond(semi1->next, semi2, var, &ub);
  char *step = omp_loop_step(semi2->next, var);
  if (omp_lb_done) {    // target: GPU が先頭の繰り返しを済ませた（omp_target_loop。この 1 つのループだけ）
    lb = arena_format(&ast_arena, "(%s) + %s * (%s)", lb, omp_lb_done, step);
    omp_lb_done = NULL;
  }
  Token *body = rp;
  Token *end = omp_skip_stmt(body);
  *rest = end;

  OmpStr pre = {0}, in = {0}, post = {0}, s = {0};
  omp_data_clauses(c, id, &pre, &in, &post);
  omp_addf(&s, "{ %s", omp_decls);
  if (decl)
    omp_addf(&s, " %s %s;", type_text, vname);
  else
    omp_addf(&s, " __typeof__(%s) %s;", vname, vname);   // 繰り返しの変数は、スレッドごと（private）
  omp_addf(&s,
           " long long __omp_lb%d = (long long)(%s), __omp_ub%d = (long long)(%s), __omp_st%d = (long long)(%s);"
           " long long __omp_it%d[6], __omp_from%d, __omp_to%d;"
           " __monocs_omp_loop_init(__omp_it%d, %d, %s, __monocs_omp_trip(__omp_lb%d, __omp_ub%d, __omp_st%d, %d));",
           id, lb, id, ub, id, step, id, id, id, id, c->schedule, c->chunk ? c->chunk : "0", id, id, id, op);
  omp_add(&s, pre.p ? pre.p : "");
  omp_addf(&s, " { %s", in.p ? in.p : "");
  omp_addf(&s,
           " while (__monocs_omp_loop_next(__omp_it%d, &__omp_from%d, &__omp_to%d))"
           " for (long long __omp_k%d = __omp_from%d; __omp_k%d < __omp_to%d; __omp_k%d++)"
           " for (int __omp_once%d = (%s = (__typeof__(%s))(__omp_lb%d + __omp_k%d * __omp_st%d), 1);"
           " __omp_once%d; __omp_once%d = 0)",
           id, id, id, id, id, id, id, id, id, vname, vname, id, id, id, id, id);
  ob_text(b, s.p);
  ob_range(b, body, end);
  OmpStr tail = {0};
  omp_addf(&tail, " %s }", post.p ? post.p : "");
  omp_addf(&tail, " __monocs_omp_loop_end(__omp_it%d, %d); }", id, c->nowait && !in_parallel_for ? 1 : 0);
  ob_text(b, tail.p);
  free(pre.p);
  free(in.p);
  free(post.p);
  free(s.p);
  free(tail.p);
}
