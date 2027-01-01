// 中間表現: 文

#include "ir_int.h"

TLS static Obj *ir_dispatch_var;    // 振り分けの番地（goto *p の値を合流させる変数）

static IrLoop *ir_find_loop(Node *target) {
  for (int i = ir_nloops - 1; i >= 0; i--)
    if (ir_loops[i].node == target)
      return &ir_loops[i];
  ir_unsupported();
}

void ir_add_succ(IrBlock *bb, IrBlock *s) {
  if (bb->succ == bb->succ_buf) {
    IrBlock **n = ir_grow(NULL, &bb->capsucc, bb->nsucc + 1, sizeof(IrBlock *));
    memcpy(n, bb->succ_buf, sizeof(IrBlock *) * bb->nsucc);
    bb->succ = n;
  } else {
    bb->succ = ir_grow(bb->succ, &bb->capsucc, bb->nsucc + 1, sizeof(IrBlock *));
  }
  bb->succ[bb->nsucc++] = s;
  ir_add_pred(s, bb);
}

// 振り分けのブロックを仕上げる（関数の終わり、ラベルを封じる前）: goto *p の番地で IR_INDBR し、後続は、この関数で
// 番号を付けたラベルごとの入口のブロック（.L.jmp.N を出してラベルのブロックへ飛ぶ）
void ir_finish_dispatch(void) {
  if (!ir_dispatch)
    ir_unsupported();   // &&label だけで goto *p がない（入口のブロックに届かない。今までのコード生成で）
  IrBlock *saved = ir_cur;
  ir_seal(ir_dispatch);
  ir_cur = ir_dispatch;
  IrInst *br = ir_new(IR_INDBR);
  br->a = ir_read_var(ir_dispatch_var, ir_dispatch);
  ir_append(ir_dispatch, br);
  int n = ir_nlabels;
  for (int i = 0; i < n; i++) {
    Node *lb = ir_labels[i].label;
    if (lb->kind != ND_LABEL || lb->lbl.id < ir_lbl_lo || lb->lbl.id >= ir_lbl_hi)
      continue;
    if (!ir_labels[i].defined)
      ir_unsupported();
    IrBlock *t = ir_new_block();
    t->jmp_id = lb->lbl.id;
    ir_add_succ(ir_dispatch, t);
    t->sealed = true;
    ir_cur = t;
    ir_jump(ir_labels[i].bb);
  }
  ir_cur = saved;
}

IrBlock *ir_label_block(Node *label) {
  int base = ir_ninlines ? ir_inlines[ir_ninlines - 1].label_base : 0;
  for (int i = base; i < ir_nlabels; i++)
    if (ir_labels[i].label == label)
      return ir_labels[i].bb;
  ir_labels = ir_grow(ir_labels, &ir_caplabels, ir_nlabels + 1, sizeof(IrLabel));
  IrBlock *bb = ir_new_block();
  ir_labels[ir_nlabels++] = (IrLabel){label, bb, false};
  return bb;
}

// 展開した関数の return: 結果の変数に書いて出口へ
static void ir_inline_return(Node *node) {
  IrInline *ctx = &ir_inlines[ir_ninlines - 1];
  Type *rty = ctx->fn->ty->return_ty;
  if (node->m.lhs && ir_struct_ty(rty)) {
    ir_copy_struct(ir_laddr(ctx->rtn_ofs), ir_expr(node->m.lhs), rty);
  } else if (node->m.lhs) {
    IrInst *v = ir_cast(ir_expr(node->m.lhs), node->m.lhs->ty, rty);
    ir_write_var(ctx->result, ir_cur, v);
  }
  ir_jump(ctx->exit);
}

// 構造体を返す（in は IR_RET）
static void ir_return_struct(IrInst *in, Node *val, Type *rty) {
  IrInst *src = ir_expr(val);
  if (ir_rtn_ptr) {
    // x8 の領域にコピーし、そのアドレスを返す（今までのコード生成と同じ）
    ir_memcpy(ir_rtn_ptr, src, rty->size);
    in->a = ir_rtn_ptr;
    return;
  }
  Type *pt = ir_reg_piece_ty(rty);
  if (pt) {
    // 部品に分けて x0・x1（HFA は v0〜v3）で返す（SROA。2026-11-21。args に部品）
    for (int64_t k = 0; k < rty->size; k += pt->size)
      ir_add_arg(in, ir_load_piece(src, k, pt));
    return;
  }
  ArgInfo ai = gen_classify(rty);
  if (ai.cls != AC_GP && ai.cls != AC_HFA)
    ir_unsupported();
  in->a = src; // アドレスから x0・x1（HFA なら v0〜v3）に読み込んで返す
  in->ty = rty;
}

static void ir_return(Node *node) {
  Type *rty = ir_fn->ty->return_ty;
  IrInst *in = ir_new(IR_RET);
  if (node->m.lhs && ir_struct_ty(rty)) {
    ir_return_struct(in, node->m.lhs, rty);
  } else if (node->m.lhs) {
    if (!ir_value_ty(rty))
      ir_unsupported();
    in->a = ir_cast(ir_expr(node->m.lhs), node->m.lhs->ty, rty);
    in->size = rty->kind != TY_BOOL ? rty->size : 0;    // 4 なら、上位 32 ビットは決まっていなくてよい（ir_use_low32）
  }
  ir_emit(in);
}

// ループの本体と、1 回ごとの式（続きのブロック cont に）
static void ir_loop_body(Node *node, IrBlock *body, IrBlock *cont, IrBlock *brk) {
  ir_cur = body;
  ir_push_loop(node, brk, cont);
  ir_stmt(node->ctrl.then);
  ir_nloops--;
  ir_jump(cont);
  ir_seal(cont);
  ir_cur = cont;
  if (node->ctrl.for_inc)
    ir_expr(node->ctrl.for_inc);
}

// ループの反転（2026-11-15）: 条件を前で 1 回、本体の後ろでもう 1 回調べる。1 回まわるごとの
// 分岐が 1 つになる（実機で配列の和のループが 25% 速くなった）。条件の式は 2 か所に出す
static void ir_rotated_for(Node *node) {
  IrBlock *body = ir_new_block(), *cont = ir_new_block(), *brk = ir_new_block();
  ir_cond(node->ctrl.cond, body, brk);
  ir_loop_body(node, body, cont, brk);
  int v0 = ir_nvals;
  ir_cond(node->ctrl.cond, body, brk);
  ir_dup_range(v0, ir_nvals);
  ir_seal(body);
  ir_seal(brk);
  ir_cur = brk;
}

static void ir_for1(Node *node);

static void ir_for(Node *node) {
  bool early = ir_contract_early;
  ir_for1(node);
  ir_contract_early = early;
}

static void ir_for1(Node *node) {
  if (node->ctrl.for_init)
    ir_stmt(node->ctrl.for_init);
  if (opt_unroll && ir_unroll_full(node)) {
    ir_report(node->tok, OI_OPTIMIZED | OI_LOOP, "loop completely unrolled");
    return;
  }
  if (ir_loop_idiom(node)) {
    ir_report(node->tok, OI_OPTIMIZED | OI_LOOP, "loop replaced by memset or memcpy");
    return;
  }
  if (ir_vectorize(node))     // できるだけまとめて進めておく。残りを下のループで
    ir_contract_early = true; // 残りも、ベクトルと同じところで積和にする（要素によって丸めが違わないように）
  IrUnroll un;
  if (opt_unroll && ir_unroll_ok(node, &un) && ir_dup_ok(node->ctrl.cond, &(int){0})) {
    ir_unroll_for(node, &un);
    return;
  }
  if (opt_unroll && ir_unroll_div(node, true))
    return;
  if (node->ctrl.cond && ir_dup_ok(node->ctrl.cond, &(int){0})) {
    ir_rotated_for(node);
    return;
  }
  IrBlock *head = ir_new_block(), *body = ir_new_block();
  IrBlock *cont = ir_new_block(), *brk = ir_new_block();
  ir_jump(head);
  ir_cur = head;
  if (node->ctrl.cond)
    ir_cond(node->ctrl.cond, body, brk);
  else
    ir_jump(body);
  ir_seal(body);
  ir_loop_body(node, body, cont, brk);
  ir_jump(head);
  ir_seal(head);
  ir_seal(brk);
  ir_cur = brk;
}

static void ir_if(Node *node) {
  IrBlock *t = ir_new_block(), *f = ir_new_block(), *end = ir_new_block();
  ir_cond(node->ctrl.cond, t, f);
  ir_seal(t);
  ir_seal(f);
  ir_cur = t;
  ir_stmt(node->ctrl.then);
  ir_jump(end);
  ir_cur = f;
  if (node->ctrl.els)
    ir_stmt(node->ctrl.els);
  ir_jump(end);
  ir_seal(end);
  ir_cur = end;
}

static void ir_do(Node *node) {
  if (opt_unroll && ir_unroll_div(node, false))
    return;
  IrBlock *body = ir_new_block(), *cont = ir_new_block(), *brk = ir_new_block();
  ir_jump(body);
  ir_cur = body;
  ir_push_loop(node, brk, cont);
  ir_stmt(node->ctrl.then);
  ir_nloops--;
  ir_jump(cont);
  ir_seal(cont);
  ir_cur = cont;
  ir_cond(node->ctrl.cond, body, brk);
  ir_seal(body);
  ir_seal(brk);
  ir_cur = brk;
}

// goto *p
static void ir_goto_expr(Node *node) {
  // 振り分けのブロックへ（番地は ir_dispatch_var で合流させる。ir_finish_dispatch）
  IrInst *v = ir_expr(node->m.lhs);
  if (ir_is_term(ir_cur->last))
    return;
  if (!ir_dispatch) {
    ir_dispatch = ir_new_block();
    ir_dispatch_var = ir_alloc(sizeof(Obj));
    ir_dispatch_var->ty = ty_ulong;
  }
  ir_write_var(ir_dispatch_var, ir_cur, v);
  ir_jump(ir_dispatch);
}

void ir_stmt(Node *node) {
  ir_set_loc(node);
  if (node->dfr_from || node->dfr_dest)
    ir_unsupported();
  switch (node->kind) {
  case ND_NULL_STMT:
    return;
  case ND_BLOCK:
    for (Node *n = node->blk.body; n; n = n->next)
      ir_stmt(n);
    return;
  case ND_EXPR_STMT:
    ir_expr(node->m.lhs);
    return;
  case ND_RETURN:
    if (ir_ninlines)
      ir_inline_return(node);
    else
      ir_return(node);
    return;
  case ND_IF:
    ir_if(node);
    return;
  case ND_FOR:
    ir_for(node);
    return;
  case ND_DO:
    ir_do(node);
    return;
  case ND_BREAK:
    ir_jump(ir_find_loop(node->jmp.parent_loop)->brk);
    return;
  case ND_SWITCH:
    ir_switch(node);
    return;
  case ND_ASM:
    ir_asm(node);
    return;
  case ND_CASE:
  case ND_DEFAULT: {
    // 前の文から落ちてくる流れと、振り分けからの分岐。どちらもここまでに出そろっているので封じる
    IrBlock *bb = ir_label_block(node);
    ir_jump(bb);
    ir_seal(bb);
    ir_cur = bb;
    return;
  }
  case ND_LABEL: {
    // goto は後からも来るので、関数の終わりで封じる
    IrBlock *bb = ir_label_block(node);
    for (int i = 0; i < ir_nlabels; i++)
      if (ir_labels[i].label == node)
        ir_labels[i].defined = true;
    ir_jump(bb);
    ir_cur = bb;
    return;
  }
  case ND_GOTO:
    ir_jump(ir_label_block(node->jmp.target));
    return;
  case ND_GOTO_EXPR:
    ir_goto_expr(node);
    return;
  case ND_CONT: {
    IrLoop *l = ir_find_loop(node->jmp.parent_loop);
    if (!l->cont)
      ir_unsupported();
    ir_jump(l->cont);
    return;
  }
  default:
    ir_unsupported();
  }
}
