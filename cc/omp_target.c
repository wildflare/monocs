// OpenMP: target のループ

#include "qpu_int.h"

// ---- target のループ（2026-12-04）----

// 式の字句に副作用（代入・増減・関数の呼び出し）がないか（GPU のために 2 回求めてよいか）
static bool omp_pure(Token *b, Token *e) {
  for (Token *t = b; t != e && t->kind != TK_EOF; t = t->next) {
    if (equal(t, "++") || equal(t, "--") || equal(t, "=") || (t->len >= 2 && t->loc[t->len - 1] == '=' &&
                                                              !equal(t, "==") && !equal(t, "!=") && !equal(t, "<=") &&
                                                              !equal(t, ">=")))
      return false;
    if (t->kind == TK_IDENT && t->next->kind == TK_LPAREN && !equal(t, "sizeof"))
      return false;
  }
  return true;
}

// GPU に出せる形の for の頭（for (int V = LB; V < UB; V++)）を読む。出せなければ理由
static const char *omp_target_head(Token *tok, Token **var, char **lb, char **ub, Token **body, Token **end) {
  if (tok->kind != TK_for)
    return "not a for loop";
  Token *lp = tok->next;
  if (lp->kind != TK_LPAREN || !equal(lp->next, "int") || lp->next->next->kind != TK_IDENT ||
      !equal(lp->next->next->next, "="))
    return "the loop must start with for (int i = …";
  Token *v = lp->next->next;
  Token *b = v->next->next, *t = b;
  for (int depth = 0; !(t->kind == TK_SEMI && depth == 0); t = t->next) {
    if (t->kind == TK_EOF)
      return "bad for loop";
    depth += t->kind == TK_LPAREN ? 1 : t->kind == TK_RPAREN ? -1 : 0;
  }
  Token *semi1 = t;
  Token *c = semi1->next;
  if (!(c->kind == TK_IDENT && equal_tok(c, v) && (equal(c->next, "<") || equal(c->next, "<="))))
    return "the loop condition must be i < N or i <= N";
  bool le = equal(c->next, "<=");
  Token *ub0 = c->next->next;
  for (t = ub0; !(t->kind == TK_SEMI); t = t->next)
    if (t->kind == TK_EOF)
      return "bad for loop";
  Token *semi2 = t;
  Token *in = semi2->next, *rp;
  if (in->kind == TK_IDENT && equal_tok(in, v) && equal(in->next, "++"))
    rp = in->next->next;
  else if (equal(in, "++") && in->next->kind == TK_IDENT && equal_tok(in->next, v))
    rp = in->next->next;
  else if (in->kind == TK_IDENT && equal_tok(in, v) && equal(in->next, "+=") && equal(in->next->next, "1"))
    rp = in->next->next->next;
  else
    return "the loop must count up by 1 (i++)";
  if (rp->kind != TK_RPAREN)
    return "the loop must count up by 1 (i++)";
  if (!omp_pure(b, semi1) || !omp_pure(ub0, semi2))
    return "the loop bounds have side effects";
  *var = v;
  *lb = omp_tok_text(b, semi1);
  char *u = omp_tok_text(ub0, semi2);
  *ub = le ? arena_format(&ast_arena, "(%s) + 1", u) : u;
  *body = rp->next;
  *end = omp_skip_stmt(rp->next);
  return NULL;
}

// "…" の中に入れる文字列（" と \ を前に \）
static char *omp_c_string(const char *s) {
  OmpStr o = {0};
  for (; *s; s++) {
    char ch[3] = {*s == '"' || *s == '\\' ? '\\' : *s, *s, 0};
    omp_add(&o, *s == '"' || *s == '\\' ? ch : ch + 1);
  }
  char *r = arena_format(&ast_arena, "%s", o.p ? o.p : "");
  free(o.p);
  return r;
}

// target … for のループ: GPU で動かせる形なら機械語を埋め込み、実行のときにランタイムが GPU で先頭の
// 16 の倍数の繰り返しを済ませる。残り（と GPU を使わないとき全部）は parallel for と同じに CPU で。
//   { long long __omp_tdoneN; { …; __omp_tdoneN = __monocs_omp_target(…); } [parallel for（下端 + done）] }
Node *omp_target_loop(Token **rest, Token *d, Token *k, Token *stmt_tok) {
  OmpClauses tc = {0};
  omp_clauses(k, &tc);
  Token *var = NULL, *body = NULL, *end = NULL;
  char *lb = NULL, *ub = NULL;
  const char *why = omp_target_head(stmt_tok, &var, &lb, &ub, &body, &end);
  if (!why && tc.firstpriv.n)
    why = "firstprivate (not yet on the GPU)";
  if (!why && tc.collapse > 2)
    why = "collapse of more than 2 loops (not on the GPU)";
  // collapse(2): 本体は for (int X = 0; X < W; X++) …だけ（W は外の繰り返しで変わらない）
  Token *xvar = NULL;
  char *inner = NULL;
  if (!why && tc.collapse == 2) {
    Token *xb, *xe;
    char *xlb;
    why = omp_target_head(body, &xvar, &xlb, &inner, &xb, &xe);
    while (xlb && (*xlb == ' ' || *xlb == '('))
      xlb++;
    if (!why && !(xlb[0] == '0' && (!xlb[1] || xlb[1] == ' ' || xlb[1] == ')')))
      why = "with collapse(2), the inner loop must start at 0";
    if (!why && xe != end)
      why = "with collapse(2), the outer loop must contain only the inner loop";
    for (Token *t = body; !why && t != xb; t = t->next)
      if (t->kind == TK_IDENT && equal_tok(t, var))
        why = "with collapse(2), the inner loop's bounds must not use the outer variable";
    if (!why) {
      body = xb;
      end = xe;
    }
  }
  QpuLoop q = {0};
  if (!why) {
    q = qg_compile(body, end, var, xvar, inner, &tc);
    why = q.why;
  }
  int id = ++omp_counter;
  char *dname = arena_format(&ast_arena, "__omp_tdone%d", id);
  char *where = omp_c_string(arena_format(&ast_arena, "%s:%d", d->file->name, d->line_no));
  const char *cond = tc.if_expr ? tc.if_expr : "1";
  OmpStr s = {0};
  if (!why) {
    unsigned info = (unsigned)q.ncode | (unsigned)q.narr << 16 | (unsigned)q.nred << 20 | (unsigned)q.nsc << 24;
    omp_addf(&s,
             "{ %s static _Alignas(8) const unsigned __omp_qcode%d[] = { %s }; void *__omp_qargs%d[] = { %s };"
             " %s = __monocs_omp_target(__omp_qcode%d, %uU, %uU, %uU, (long long)(%s), (long long)(%s),"
             " (long long)(%s), __omp_qargs%d, (%s) != 0, \"%s\"); }",
             omp_decls, id, q.words, id, q.args, dname, id, info, q.shape, q.red, lb, ub, inner ? inner : "0", id,
             cond, where);
  } else {
    omp_addf(&s, "{ %s %s = __monocs_omp_target(0, 0U, 0U, 0U, 0LL, 0LL, 0LL, 0, (%s) != 0, \"%s\\t%s\"); }",
             omp_decls, dname, cond, where, omp_c_string(why));
  }
  free(q.words);
  free(q.args);

  enter_scope();
  Obj *dv = new_lvar(ty_llong);
  push_var_name2(dname, strlen(dname), d, dv);
  OmpBuild b;
  ob_init(&b);
  ob_text(&b, s.p);
  free(s.p);
  Token *dummy;
  Node *call = stmt(&dummy, ob_finish(&b, omp_tokenize("")), NULL);
  omp_lb_done = dname;
  Node *par = omp_parallel(rest, d, k, true, stmt_tok);
  omp_lb_done = NULL;
  leave_scope();
  Node *blk = new_node(ND_BLOCK, d);
  blk->blk.body = call;
  call->next = par;
  add_type(blk);
  return blk;
}
