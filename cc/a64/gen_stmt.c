// コード生成: 文、defer

#include "../gen_int.h"

static bool gen_unreachable_stmt(Node *node);

void gen_defr(Node *node) {
  DeferStmt *defr = node->dfr_from;
  DeferStmt *end = node->dfr_dest;
  char buf[STRBUF_SZ];

  while (defr != end) {
    if (defr->kind == DF_VLA_DEALLOC) {
      while (defr->next != end && defr->next->kind == DF_VLA_DEALLOC)
        defr = defr->next;

      if (!codegen_fn->dealloc_vla) {
        defr = defr->next;
        continue;
      }

      Obj *vla = defr->next ? defr->next->vla : NULL;
      if (vla)
        Printftn("ldr x16, %s", mem_op(buf, vla->ofs, vla->ptr, 8, "x17"));
      else
        Printftn("ldr x16, %s", mem_op(buf, -vla_base_ofs, lvar_ptr, 8, "x17"));
      Printstn("mov sp, x16");

      defr = defr->next;
      continue;
    }
    if (defr->kind == DF_CLEANUP_FN) {
      gen_void_expr(defr->cleanup_fn);
      defr = defr->next;
      continue;
    }
    if (defr->kind == DF_DEFER_STMT) {
      gen_stmt(defr->stmt);
      defr = defr->next;
      continue;
    }
    internal_error();
  }
}

// 今までのコード生成の行の印（opt_line_info。内蔵アセンブラが行の表に足す。中間表現の関数は ir_*.c。2026-12-03）
TLS int lm_file = -1, lm_line;

void line_mark(Token *tok) {
  if (!opt_line_info || reg_analysis || !tok || !tok->display_line_no)
    return;
  if (tok->display_file_no == lm_file && tok->display_line_no == lm_line)
    return;
  lm_file = tok->display_file_no;
  lm_line = tok->display_line_no;
  Printftn(".slimcc_line %d %d", lm_file, lm_line);
}

void print_loc(Token *tok) {
  TLS static int file_no, line_no, id;

  // 初めてのファイルは、番号が前と同じ（最初は 0）でも登録する
  bool used = debug_file_used[tok->display_file_no];
  if (used && file_no == tok->display_file_no && line_no == tok->display_line_no)
    return;

  line_no = tok->display_line_no;
  file_no = tok->display_file_no;
  if (!used) {
    debug_file_used[file_no] = true;
    debug_file_id[file_no] = ++id;   // .file の番号は 1 から（0 は DWARF 5 だけの特別な番号）
    strarray_push(&debug_files, display_files.data[file_no]);
  }
  Printftn(".loc %d %d", debug_file_id[file_no], line_no);
}

static bool gen_block_stmt(Node *node, bool is_reach) {
  name_labels(node->blk.local_labels);
  for (Node *n = node->blk.body; n; n = n->next) {
    if (is_reach)
      is_reach = gen_reachable_stmt(n);
    else
      is_reach = gen_unreachable_stmt(n);
  }
  if (is_reach)
    gen_defr(node);
  return is_reach;
}

static bool gen_skip_unreachable_stmt(Node *node, bool is_reach, const char *lbl) {
  if (!node)
    return is_reach;
  if (!is_reach)
    return gen_unreachable_stmt(node);

  Printftn("b %s", lbl);
  gen_unreachable_stmt(node);
  Printfsn("%s:", lbl);
  return true;
}

static bool gen_if_stmt_const(Node *node, bool cond, const char *else_label) {
  if (cond) {
    bool is_reach = gen_reachable_stmt(node->ctrl.then);
    return gen_skip_unreachable_stmt(node->ctrl.els, is_reach, else_label);
  }
  bool is_reach = node->ctrl.els ? gen_reachable_stmt(node->ctrl.els) : true;
  return gen_skip_unreachable_stmt(node->ctrl.then, is_reach, else_label);
}

static bool gen_if_stmt(Node *node, bool is_reach) {
  int64_t c = count();
  char else_label[STRBUF_SZ];
  snprintf(else_label, STRBUF_SZ, ".L.else.%" PRIi64, c);

  if (!is_reach) {
    is_reach = gen_unreachable_stmt(node->ctrl.then);
    return gen_skip_unreachable_stmt(node->ctrl.els, is_reach, else_label);
  }

  int64_t val;
  if (is_const_expr(node->ctrl.cond, &val))
    return gen_if_stmt_const(node, val, else_label);

  bool flip, is_void;
  Node *expr = bool_expr_opt(node->ctrl.cond, &flip, &is_void);
  if (expr && is_void) {
    gen_void_expr(expr);
    return gen_if_stmt_const(node, flip, else_label);
  }

  gen_cond(node->ctrl.cond, false, else_label);
  is_reach = gen_reachable_stmt(node->ctrl.then);
  if (!node->ctrl.els) {
    Printfsn("%s:", else_label);
    return true;
  }

  if (is_reach)
    Printftn("b .L.end.%" PRIi64, c);
  Printfsn("%s:", else_label);
  bool is_reach2 = gen_reachable_stmt(node->ctrl.els);
  if (is_reach)
    Printfsn(".L.end.%" PRIi64 ":", c);
  return is_reach | is_reach2;
}

// 到達しない文は生成しない（x86-64 版と同じ判定）。
// goto、break、continue、return、戻らない関数の呼び出しの後や、定数の条件で選ばれない側が対象。
// ラベルや case があれば、そこから再び到達しうる
bool gen_reachable_stmt(Node *node) {
  if (opt_g)
    print_loc(node->tok);
  line_mark(node->tok);

  switch (node->kind) {
  case ND_IF:
    return gen_if_stmt(node, true);
  case ND_BLOCK:
    return gen_block_stmt(node, true);
  case ND_GOTO:
  case ND_GOTO_EXPR:
  case ND_BREAK:
  case ND_CONT:
  case ND_RETURN:
    gen_stmt(node);
    return false;
  case ND_EXPR_STMT:
    if (node->m.lhs->kind == ND_UNREACHABLE)
      return false;
    if (node->m.lhs->kind == ND_FUNCALL &&
        is_direct_fncall(node->m.lhs->call.expr) &&
        node->m.lhs->call.expr->m.var->is_noreturn) {
      gen_stmt(node);
      return false;
    }
  }
  gen_stmt(node);
  return true;
}

static bool gen_unreachable_stmt(Node *node) {
  if (opt_g)
    print_loc(node->tok);
  line_mark(node->tok);

  switch (node->kind) {
  case ND_IF:
    return gen_if_stmt(node, false);
  case ND_BLOCK:
    return gen_block_stmt(node, false);
  case ND_CASE:
  case ND_DEFAULT:
  case ND_LABEL:
    gen_stmt(node);
    return true;
  case ND_FOR:
  case ND_DO:
  case ND_SWITCH:
    if (node->ctrl.then->no_label)
      return false;
    gen_stmt(node);
    return true;
  }
  return false;
}

void gen_stmt_naked(Node *node) {
  switch (node->kind) {
  case ND_NULL_STMT: {
    return;
  }
  case ND_BLOCK:
    if (has_defr(node))
      break;
    for (Node *n = node->blk.body; n; n = n->next)
      gen_stmt_naked(n);
    return;
  case ND_ASM:
    if (!is_plain_asm(node))
      break;
    gen_asm(node);
    return;
  }
  error_tok(node->tok, "unsupported statement in naked function");
}

static void gen_return(Node *node) {
  if (codegen_fn->is_noreturn)
    error_tok(node->tok, "function is noreturn");

  if (!node->m.lhs) {
    gen_defr(node);
    Printftn("b .L.rtn.%" PRIi64, rtn_label);
    return;
  }

  Type *ty = node->m.lhs->ty;

  if (ty->size <= 0) {
    gen_defr(node);
    gen_void_expr(node->m.lhs);
    Printftn("b .L.rtn.%" PRIi64, rtn_label);
    return;
  }

  gen_expr(node->m.lhs);

  if (ty->kind == TY_STRUCT || ty->kind == TY_UNION || ty->kind == TY_BITINT) {
    if (is_mem_rtn(ty)) {
      if (ty->kind == TY_BITINT)
        Printstn("mov x0, x20");
      copy_struct_mem();
      if (has_defr(node)) {
        gen_push();
        gen_defr(node);
        gen_pop("x0");
      }
      Printftn("b .L.rtn.%" PRIi64, rtn_label);
      return;
    }

    // 値を BUF に移してから（defer の間も残るように）レジスタに読み込む
    tmpbuf(ty->size);
    if (ty->kind != TY_BITINT)
      gen_mem_copy("x0", "x20", ty->size);
    if (has_defr(node)) {
      push_bitint(ty->size);
      gen_defr(node);
      int pos = pop_bitint(ty->size);
      add_imm("x2", lvar_ptr, pos);
      gen_mem_copy("x2", "x20", ty->size);
    }
    Printstn("mov x0, x20");
    copy_struct_reg();
    Printftn("b .L.rtn.%" PRIi64, rtn_label);
    return;
  }
  if (has_defr(node)) {
    push_by_ty(ty);
    gen_defr(node);
    pop_by_ty(ty);
  }
  Printftn("b .L.rtn.%" PRIi64, rtn_label);
}

static void gen_switch(Node *node) {
  int64_t c = node->ctrl.id = count();
  gen_expr(node->ctrl.cond);

  bool is64 = node->ctrl.cond->ty->size == 8;
  const char *a = is64 ? "x0" : "w0";
  const char *t = is64 ? "x1" : "w1";

  int64_t case_cnt = 1;
  Node *label = NULL;
  for (CaseRange *cr = node->ctrl.sw_cases; cr; cr = cr->next) {
    if (cr->label == node->ctrl.sw_default)
      continue;

    if (label != cr->label) {
      label = cr->label;
      label->cases.id = ++case_cnt;
    }

    if (cr->hi == cr->lo) {
      cmp_imm(a, cr->lo);
      Printftn("b.eq .L.case.%" PRIi64 ".%" PRIi64, c, case_cnt);
      continue;
    }
    if (cr->lo == 0) {
      cmp_imm(a, cr->hi);
      Printftn("b.ls .L.case.%" PRIi64 ".%" PRIi64, c, case_cnt);
      continue;
    }
    mov_imm(is64 ? "x16" : "w16", cr->lo);
    Printftn("sub %s, %s, %s", t, a, is64 ? "x16" : "w16");
    cmp_imm(t, (uint64_t)cr->hi - cr->lo);
    Printftn("b.ls .L.case.%" PRIi64 ".%" PRIi64, c, case_cnt);
  }

  if (node->ctrl.sw_default)
    Printftn("b .L.default.%" PRIi64, c);
  else
    Printftn("b .L.brk.%" PRIi64, c);
  gen_stmt(node->ctrl.then);
  Printfsn(".L.brk.%" PRIi64 ":", c);
}

void gen_stmt(Node *node) {
  if (opt_g)
    print_loc(node->tok);
  line_mark(node->tok);

  switch (node->kind) {
  case ND_NULL_STMT: {
    return;
  }
  case ND_IF: {
    gen_if_stmt(node, true);
    return;
  }
  case ND_FOR: {
    int64_t c = node->ctrl.id = count();
    char brk[STRBUF_SZ];
    snprintf(brk, STRBUF_SZ, ".L.brk.%" PRIi64, c);

    if (node->ctrl.for_init)
      gen_stmt(node->ctrl.for_init);
    loop_depth++;
    Printfsn(".L.begin.%" PRIi64 ":", c);
    if (node->ctrl.cond)
      gen_cond(node->ctrl.cond, false, brk);
    gen_stmt(node->ctrl.then);
    Printfsn(".L.cont.%" PRIi64 ":", c);
    if (node->ctrl.for_inc)
      gen_void_expr(node->ctrl.for_inc);
    gen_defr(node);
    loop_depth--;
    Printftn("b .L.begin.%" PRIi64, c);
    Printfsn("%s:", brk);
    return;
  }
  case ND_DO: {
    int64_t c = node->ctrl.id = count();
    char bg[STRBUF_SZ];
    snprintf(bg, STRBUF_SZ, ".L.begin.%" PRIi64, c);

    Printfsn("%s:", bg);
    loop_depth++;
    gen_stmt(node->ctrl.then);
    Printfsn(".L.cont.%" PRIi64 ":", c);
    gen_cond(node->ctrl.cond, true, bg);
    loop_depth--;
    Printfsn(".L.brk.%" PRIi64 ":", c);
    return;
  }
  case ND_SWITCH:
    gen_switch(node);
    return;
  case ND_BLOCK:
    gen_block_stmt(node, true);
    return;
  case ND_BREAK:
    gen_defr(node);
    Printftn("b .L.brk.%" PRIi64, node->jmp.parent_loop->ctrl.id);
    return;
  case ND_CONT:
    gen_defr(node);
    Printftn("b .L.cont.%" PRIi64, node->jmp.parent_loop->ctrl.id);
    return;
  case ND_GOTO:
    gen_defr(node);
    Printftn("b .L.jmp.%" PRIi64, node->jmp.target->lbl.id);
    return;
  case ND_GOTO_EXPR:
    gen_expr(node->m.lhs);
    Printstn("br x0");
    return;
  case ND_DEFAULT:
    Printfsn(".L.default.%" PRIi64 ":", node->cases.parent_sw->ctrl.id);
    return;
  case ND_CASE:
    Printfsn(".L.case.%" PRIi64 ".%" PRIi64 ":", node->cases.parent_sw->ctrl.id,
             node->cases.id);
    return;
  case ND_LABEL:
    if (node->lbl.id)
      Printfsn(".L.jmp.%" PRIi64 ":", node->lbl.id);
    return;
  case ND_RETURN:
    gen_return(node);
    return;
  case ND_EXPR_STMT: {
    gen_void_expr(node->m.lhs);
    return;
  }
  case ND_ASM: {
    gen_asm(node);
    return;
  }
  }

  error_tok(node->tok, "invalid statement");
}
