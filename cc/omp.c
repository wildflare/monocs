// OpenMP: 指示の振り分け、parallel、ループでない指示

#include "omp_int.h"

// ---- 指示 ----

// #pragma omp …（tok は TK_PRAGMA の omp）と、その次の文。置き換えた文を返す（なければ NULL）
// parallel [for]。d は parallel（か target）の字句、k は節の始め。is_for なら次の文は for（omp_for_loop）
Node *omp_parallel(Token **rest, Token *d, Token *k, bool is_for, Token *stmt_tok) {
  OmpClauses c = {0};
  {
    omp_clauses(k, &c);
    // 本文: { [firstprivate の受け取り] { [private などの宣言] 文 [reduction] } }
    Token *end;
    OmpBuild b;
    ob_init(&b);
    if (is_for) {
      // parallel for: 節は for の側で扱う（num_threads・if は parallel）
      ob_text(&b, "{");
      omp_for_loop(&b, &end, stmt_tok, &c, true);
      ob_text(&b, "}");
    } else {
      end = omp_skip_stmt(stmt_tok);
      OmpStr pre = {0}, in = {0}, post = {0}, s = {0};
      omp_data_clauses(&c, ++omp_counter, &pre, &in, &post);
      omp_addf(&s, "{ %s %s { %s", omp_decls, pre.p ? pre.p : "", in.p ? in.p : "");
      ob_text(&b, s.p);
      ob_range(&b, stmt_tok, end);
      OmpStr t = {0};
      omp_addf(&t, " %s } }", post.p ? post.p : "");
      ob_text(&b, t.p);
      free(pre.p);
      free(in.p);
      free(post.p);
      free(s.p);
      free(t.p);
    }
    Token *eof = omp_tokenize("");
    Token *body = ob_finish(&b, eof);

    return omp_outline_region(body, d, c.num_threads, c.if_expr, end, rest);
  }
}

// 指示の行の中の for（次の行の頭の for は、指示のあとの文）
static bool omp_is_for(Token *t) {
  return !t->at_bol && (t->kind == TK_for || equal(t, "for"));
}

// 文 [body, end) を before と after ではさんで { … } の文にする
static Node *omp_wrap(Token **rest, const char *before, Token *body, Token *end, const char *after) {
  OmpBuild b;
  ob_init(&b);
  OmpStr s = {0};
  omp_addf(&s, "{ %s %s", omp_decls, before);
  ob_text(&b, s.p);
  free(s.p);
  if (body)
    ob_range(&b, body, end);
  ob_text(&b, after);
  return stmt(rest, ob_finish(&b, end), NULL);
}

static Node *omp_parallel_directive(Token **rest, Token *d, Token *stmt_tok) {
  Token *k = d->next;
  bool is_for = false;
  if (omp_is_for(k)) {
    is_for = true;
    k = k->next;
    if (equal(k, "simd"))
      k = k->next;
  } else if (equal(k, "sections")) {
    error_tok(k, "OpenMP: sections is not supported");
  }
  return omp_parallel(rest, d, k, is_for, stmt_tok);
}

// target（2026-12-04）: GPU（デバイス）で動かす印。繰り返しを分けるループは omp_target_loop（形が合えば
// GPU の機械語も作る）、ほかは CPU で動かす（OpenMP が認める、デバイスがないときの動き）。
// メモリは ARM と共有なので map は何もしない。
//   target [teams] [distribute] [parallel] [for|loop] [simd]: 繰り返しを分ける語（distribute・for・loop）が
//   あれば parallel for と同じ、parallel だけなら parallel、ほかは文をそのまま 1 回。
//   target data: 文をそのまま。target enter data・exit data・update: 何もしない。
static Node *omp_target_directive(Token **rest, Token *d, Token *stmt_tok) {
  OmpClauses c = {0};
  Token *k = d->next;
  if (!k->at_bol && equal(k, "data")) {
    omp_clauses(k->next, &c);
    return stmt(rest, stmt_tok, NULL);
  }
  if (!k->at_bol && (equal(k, "enter") || equal(k, "exit") || equal(k, "update"))) {
    *rest = stmt_tok;
    return NULL;
  }
  bool par = false, loop = false;
  for (; k->kind != TK_EOF && !k->at_bol; k = k->next) {
    if (equal(k, "teams") || equal(k, "simd"))
      continue;
    if (equal(k, "parallel")) {
      par = true;
      continue;
    }
    if (equal(k, "distribute") || equal(k, "loop") || omp_is_for(k)) {
      loop = true;
      continue;
    }
    break;
  }
  if (loop)
    return omp_target_loop(rest, d, k, stmt_tok);
  if (par)
    return omp_parallel(rest, d, k, false, stmt_tok);
  omp_clauses(k, &c);
  return stmt(rest, stmt_tok, NULL);
}

static Node *omp_for_directive(Token **rest, Token *d, Token *stmt_tok) {
  OmpClauses c = {0};
  Token *k = d->next;
  if (equal(k, "simd"))
    k = k->next;
  omp_clauses(k, &c);
  Token *end;
  OmpBuild b;
  ob_init(&b);
  omp_for_loop(&b, &end, stmt_tok, &c, false);
  Token *t = ob_finish(&b, end);
  return stmt(rest, t, NULL);
}

Node *omp_directive(Token **rest, Token *tok) {
  omp_file = tok->file;
  Token *line_end = omp_skip_line(tok);   // 指示のあとの文（指示の行の次）
  Token *d = tok->next;

  if (equal(d, "parallel"))
    return omp_parallel_directive(rest, d, line_end);
  if (equal(d, "target"))
    return omp_target_directive(rest, d, line_end);
  if (d->kind == TK_for || equal(d, "for"))
    return omp_for_directive(rest, d, line_end);

  if (equal(d, "critical") || equal(d, "atomic"))
    return omp_wrap(rest, "__monocs_omp_lock();", line_end, omp_skip_stmt(line_end), " __monocs_omp_unlock(); }");

  if (equal(d, "single")) {
    OmpClauses c = {0};
    omp_clauses(d->next, &c);
    return omp_wrap(rest, "if (__monocs_omp_single())", line_end, omp_skip_stmt(line_end),
                    c.nowait ? " }" : " __monocs_omp_barrier(); }");
  }
  if (equal(d, "master") || equal(d, "masked")) {
    OmpClauses c = {0};
    omp_clauses(d->next, &c);
    return omp_wrap(rest, "if (omp_get_thread_num() == 0)", line_end, omp_skip_stmt(line_end), " }");
  }

  if (equal(d, "task"))       // その場で動かす（OpenMP が認める、遅らせない task と同じ）
    return stmt(rest, line_end, NULL);

  if (equal(d, "barrier"))
    return omp_wrap(rest, "__monocs_omp_barrier();", NULL, line_end, " }");
  if (equal(d, "flush"))
    return omp_wrap(rest, "__monocs_omp_flush();", NULL, line_end, " }");
  if (equal(d, "taskwait") || equal(d, "taskyield"))
    return omp_wrap(rest, ";", NULL, line_end, " }");

  if (equal(d, "simd") || equal(d, "declare") || equal(d, "ordered") || equal(d, "end") || equal(d, "requires")) {
    *rest = line_end;       // 読み捨てる（次の文はそのまま）
    return NULL;
  }
  if (equal(d, "threadprivate"))
    error_tok(d, "OpenMP: threadprivate is not supported");
  error_tok(d, "OpenMP: unsupported directive");
}
