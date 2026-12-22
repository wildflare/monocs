// OpenMP: #pragma omp for の繰り返しを書き換える

#include "omp_int.h"

// ---- #pragma omp for: 繰り返しを書き換える ----

// for (INIT; COND; INC) BODY の字句を、受け持ちの範囲だけを回す形にして b に足す（BODY は元の字句）。
// tok は for。*rest は文の次
void omp_for_loop(OmpBuild *b, Token **rest, Token *tok, OmpClauses *c, bool in_parallel_for) {
  int id = ++omp_counter;
  if (tok->kind != TK_for)
    error_tok(tok, "OpenMP: expected a for loop");
  Token *lp = skip_tk(tok->next, TK_LPAREN);
  Token *rp = skip_paren(lp);            // ) の次
  // INIT: [型] VAR = LB
  Token *semi1 = lp;
  for (int depth = 0; !(semi1->kind == TK_SEMI && depth == 0); semi1 = semi1->next) {
    if (semi1->kind == TK_EOF)
      error_tok(tok, "OpenMP: bad for loop");
    if (semi1->kind == TK_LPAREN)
      depth++;
    else if (semi1->kind == TK_RPAREN)
      depth--;
  }
  Token *semi2 = semi1->next;
  for (int depth = 0; !(semi2->kind == TK_SEMI && depth == 0); semi2 = semi2->next) {
    if (semi2->kind == TK_EOF)
      error_tok(tok, "OpenMP: bad for loop");
    if (semi2->kind == TK_LPAREN)
      depth++;
    else if (semi2->kind == TK_RPAREN)
      depth--;
  }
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
  bool decl = var != lp;        // for (int i = …)
  char *vname = omp_name(var);
  char *type_text = decl ? omp_tok_text(lp, var) : NULL;
  char *lb = omp_tok_text(assign->next, semi1);
  // COND: VAR op UB か UB op VAR
  Token *ct = semi1->next;
  int op;
  char *ub;
  static const char *const ops[] = {"<", "<=", ">", ">=", "!="};
  Token *optok = NULL;
  if (ct->kind == TK_IDENT && equal_tok(ct, var)) {
    optok = ct->next;
    ub = omp_tok_text(optok->next, semi2);
  } else {
    optok = ct;
    for (int depth = 0; optok != semi2; optok = optok->next) {
      if (optok->kind == TK_LPAREN)
        depth++;
      else if (optok->kind == TK_RPAREN)
        depth--;
      else if (depth == 0 && optok->next != semi2 && optok->next->kind == TK_IDENT && equal_tok(optok->next, var) &&
               optok->next->next == semi2)
        break;
    }
    if (optok == semi2)
      error_tok(ct, "OpenMP: the loop condition must compare the loop variable");
    ub = omp_tok_text(ct, optok);
  }
  op = -1;
  for (int i = 0; i < 5; i++)
    if (equal(optok, ops[i]))
      op = i;
  if (op < 0)
    error_tok(optok, "OpenMP: the loop condition must be < <= > >= or !=");
  if (optok == ct || !(ct->kind == TK_IDENT && equal_tok(ct, var))) {
    static const int flip[] = {2, 3, 0, 1, 4};   // a < i は i > a
    op = flip[op];
  }
  // INC: VAR++ ++VAR VAR-- --VAR VAR += E VAR -= E VAR = VAR + E VAR = VAR - E VAR = E + VAR
  Token *it = semi2->next;
  Token *rparen = it;
  for (int depth = 0;; rparen = rparen->next) {
    if (rparen->kind == TK_LPAREN)
      depth++;
    else if (rparen->kind == TK_RPAREN && depth-- == 0)
      break;
  }
  char *step = NULL;
  if (it->kind == TK_IDENT && equal_tok(it, var) && (equal(it->next, "++") || equal(it->next, "--")) &&
      it->next->next == rparen)
    step = equal(it->next, "++") ? "1" : "-1";
  else if ((equal(it, "++") || equal(it, "--")) && it->next->kind == TK_IDENT && equal_tok(it->next, var) &&
           it->next->next == rparen)
    step = equal(it, "++") ? "1" : "-1";
  else if (it->kind == TK_IDENT && equal_tok(it, var) && (equal(it->next, "+=") || equal(it->next, "-="))) {
    char *e = omp_tok_text(it->next->next, rparen);
    step = arena_format(&ast_arena, equal(it->next, "+=") ? "(%s)" : "-(%s)", e);
  } else if (it->kind == TK_IDENT && equal_tok(it, var) && equal(it->next, "=")) {
    Token *r = it->next->next;
    if (r->kind == TK_IDENT && equal_tok(r, var) && (equal(r->next, "+") || equal(r->next, "-"))) {
      char *e = omp_tok_text(r->next->next, rparen);
      step = arena_format(&ast_arena, equal(r->next, "+") ? "(%s)" : "-(%s)", e);
    } else {
      // VAR = E + VAR
      Token *plus = r;
      while (plus != rparen && !(equal(plus, "+") && plus->next->kind == TK_IDENT && equal_tok(plus->next, var) &&
                                 plus->next->next == rparen))
        plus = plus->next;
      if (plus != rparen)
        step = arena_format(&ast_arena, "(%s)", omp_tok_text(r, plus));
    }
  }
  if (!step)
    error_tok(it, "OpenMP: the loop increment must be ++, --, += or -= of the loop variable");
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
