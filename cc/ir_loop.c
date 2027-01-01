// 中間表現: ループの反転・展開

#include "ir_int.h"

// ループの条件の式を 2 か所に出してよいか（ラベル・文の式・宣言を含まない、小さな式）。*n は節点の数。
// メモリを読む条件（while (*s) など）も出さない: 反転すると、本体の中の同じ読み出しを条件で読んだ値で
// 置き換えられなくなり（前と後ろの 2 か所から来る）、1 回ごとの読み出しが増える
bool ir_dup_ok(Node *n, int *count) {
  if (!n)
    return true;
  if (++*count > 40 || n->dfr_from || n->dfr_dest)
    return false;
  switch (n->kind) {
  case ND_NUM: case ND_VAR:
    return true;
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_ASSIGN: case ND_ARITH_ASSIGN: case ND_POST_INCDEC: case ND_COMMA:
  case ND_LOGAND: case ND_LOGOR:
    return ir_dup_ok(n->m.lhs, count) && ir_dup_ok(n->m.rhs, count);
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_RBIT: case ND_CLZ: case ND_NOT: case ND_CAST: case ND_ADDR:
    return ir_dup_ok(n->m.lhs, count);
  case ND_COND:
    return ir_dup_ok(n->ctrl.cond, count) && ir_dup_ok(n->ctrl.then, count) &&
           ir_dup_ok(n->ctrl.els, count);
  default:
    return false;
  }
}

Node *ir_strip_cast(Node *n) {
  while (n && n->kind == ND_CAST && is_integer(n->ty))
    n = n->m.lhs;
  return n;
}

bool ir_const_node(Node *n, int64_t *v) {
  n = ir_strip_cast(n);
  if (!n || n->kind != ND_NUM || !is_integer(n->ty))
    return false;
  *v = n->num.val;
  return true;
}

// 書き換えられる変数（代入・複合代入・増減の左辺）が var か
static bool ir_writes_var(Node *lhs, Obj *var) {
  lhs = ir_strip_cast(lhs);
  return var && lhs && lhs->kind == ND_VAR && lhs->m.var == var;
}

// 本体を 2 か所に出してよいか（V・E を書き換えない、ラベル・switch・asm・ループなどがない）。*count は
// 節点の数。中にループがあるもの（いちばん内側でないループ）は展開しない（本体ごと 3 つになってコードが
// 膨れ、外側の分岐が減るだけ）
//
// 全部開くときに、関数の呼び出しを何個の節点と数えるか: 命令になる数学の関数・その場に展開する小さな関数は、その大きさ。
// ほかは、開く得が小さい（呼び出しの時間のほうが大きい）ので大きく
static int ir_full_call_size(Node *n) {
  Node *f = n->call.expr;
  while (f && (f->kind == ND_CAST || f->kind == ND_ADDR || f->kind == ND_DEREF))
    f = f->m.lhs;
  Obj *fn = f && f->kind == ND_VAR ? f->m.var : NULL;
  if (!fn || !fn->name)
    return 30;
  if (ir_math_kind(fn) >= 0)
    return 2;
  if (!fn->is_static || !gen_ready(fn) || !fn->ir_leaf || fn->ir_size <= 0)
    return 30;
  return fn->ir_size <= 12 ? fn->ir_size : 1000;    // 大きな関数の展開は最初の 1 か所だけ（ir_once）なので、並べない
}

bool ir_unroll_body_ok(Node *n, IrUnroll *u, int *count) {
  if (!n)
    return true;
  if (++*count > (u->full ? 500 : 40) || n->dfr_from || n->dfr_dest)
    return false;
  switch (n->kind) {
  case ND_NUM: case ND_VAR: case ND_NULL_EXPR: case ND_NULL_STMT: case ND_BREAK: case ND_CONT:
    return true;
  case ND_ASSIGN: case ND_ARITH_ASSIGN: case ND_POST_INCDEC:
    if (ir_writes_var(n->m.lhs, u->var) || ir_writes_var(n->m.lhs, u->bound))
      return false;
    // fallthrough
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_COMMA: case ND_LOGAND: case ND_LOGOR: case ND_CHAIN:
    return ir_unroll_body_ok(n->m.lhs, u, count) && ir_unroll_body_ok(n->m.rhs, u, count);
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_RBIT: case ND_CLZ: case ND_NOT: case ND_CAST: case ND_DEREF:
  case ND_MEMBER: case ND_ADDR: case ND_EXPR_STMT: case ND_RETURN:
    return ir_unroll_body_ok(n->m.lhs, u, count);
  case ND_COND: case ND_IF:
    return ir_unroll_body_ok(n->ctrl.cond, u, count) && ir_unroll_body_ok(n->ctrl.then, u, count) &&
           ir_unroll_body_ok(n->ctrl.els, u, count);
  case ND_FOR: {
    int trips, size;
    Obj *iv;
    int64_t step;
    if (!u->full || !ir_full_ok(n, &trips, &size) || !ir_loop_step(n->ctrl.for_inc, &iv, &step) || iv == u->var ||
        !ir_unroll_body_ok(n->ctrl.then, u, &(int){0}))
      return false;
    *count += size;
    return true;
  }
  case ND_BLOCK:
    if (n->blk.local_labels)
      return false;
    for (Node *c = n->blk.body; c; c = c->next)
      if (!ir_unroll_body_ok(c, u, count))
        return false;
    return true;
  case ND_FUNCALL:
    if (n->call.alloca_args || !ir_unroll_body_ok(n->call.expr, u, count))
      return false;
    if (u->full)
      *count += ir_full_call_size(n);
    for (Obj *a = n->call.args; a; a = a->param_next)
      if (!ir_unroll_body_ok(a->arg_expr, u, count))
        return false;
    return true;
  default:
    return false;  // ラベル・case・switch・asm・goto・文の式・可変長配列など
  }
}

// 増やす式 V++・V--・V += c・V -= c から、V（SSA の整数）と 1 回に足す量
bool ir_loop_step(Node *inc, Obj **var, int64_t *step) {
  // 値を使わない式（void への変換）、後置の増減を「足してから戻す」にした形（parse_expr.c の new_inc_dec）
  while (inc->kind == ND_CAST)
    inc = inc->m.lhs;
  if (inc->kind == ND_ADD && inc->m.rhs && inc->m.rhs->kind == ND_NUM)
    inc = ir_strip_cast(inc->m.lhs);
  if (inc->kind != ND_POST_INCDEC && inc->kind != ND_ARITH_ASSIGN)
    return false;
  Node *lv = ir_strip_cast(inc->m.lhs);
  if (!lv || lv->kind != ND_VAR)
    return false;
  *var = lv->m.var;
  if (!ir_is_ssa_var(*var) || !is_integer((*var)->ty) || (*var)->ty->kind == TY_BOOL || !ir_const_node(inc->m.rhs, step))
    return false;
  if (inc->kind == ND_ARITH_ASSIGN && inc->arith_kind == ND_SUB)
    *step = -*step;
  else if (inc->kind == ND_ARITH_ASSIGN && inc->arith_kind != ND_ADD)
    return false;
  return true;
}

bool ir_unroll_ok(Node *node, IrUnroll *u) {
  Node *cond = node->ctrl.cond, *inc = node->ctrl.for_inc;
  if (!cond || !inc || !node->ctrl.then)
    return false;
  Obj *var;
  if (!ir_loop_step(inc, &var, &u->step) || !ir_is_signed(var->ty))
    return false;
  if (u->step == 0 || u->step > (1 << 20) || u->step < -(1 << 20))
    return false;
  // 条件: V op E か E op V
  int k = cond->kind;
  if (k != ND_LT && k != ND_LE && k != ND_GT && k != ND_GE)
    return false;
  Node *l = ir_strip_cast(cond->m.lhs), *r = ir_strip_cast(cond->m.rhs);
  Node *e;
  bool up;  // V が増えると、いつか成り立たなくなる向き
  if (l && l->kind == ND_VAR && l->m.var == var) {
    e = r;
    up = k == ND_LT || k == ND_LE;
  } else if (r && r->kind == ND_VAR && r->m.var == var) {
    e = l;
    up = k == ND_GT || k == ND_GE;
  } else {
    return false;
  }
  if (up != (u->step > 0))
    return false;
  // 比べる型も符号つき（符号なしに変換して比べると、向きが変わりうる）
  if (!ir_is_signed(cond->m.lhs->ty))
    return false;
  u->var = var;
  u->bound = NULL;
  u->full = false;
  if (!e)
    return false;
  if (e->kind == ND_VAR) {
    if (!ir_is_ssa_var(e->m.var) || e->m.var == var)
      return false;
    u->bound = e->m.var;
  } else if (e->kind != ND_NUM && !(is_integer(e->ty) && is_const_expr(e, &(int64_t){0}))) {
    return false;   // 定数の式（W - 1 など）はよい
  }
  int count = 0;
  return ir_unroll_body_ok(node->ctrl.then, u, &count);
}

// 本体を 1 つ出す（continue は cont へ。cont で V を増やして next へ）
void ir_unroll_copy(Node *node, IrBlock *brk, IrBlock *next) {
  IrBlock *cont = ir_new_block();
  ir_push_loop(node, brk, cont);
  ir_stmt(node->ctrl.then);
  ir_nloops--;
  ir_jump(cont);
  ir_seal(cont);
  ir_cur = cont;
  if (node->ctrl.for_inc)
    ir_expr(node->ctrl.for_inc);
  ir_jump(next);
}

// 文 n が V /= 定数 か V = V / 定数 なら、その V
static Obj *ir_div_step(Node *n) {
  while (n && (n->kind == ND_EXPR_STMT || (n->kind == ND_CAST && n->ty->kind == TY_VOID)))
    n = n->m.lhs;
  Node *lv = n && (n->kind == ND_ARITH_ASSIGN || n->kind == ND_ASSIGN) ? ir_strip_cast(n->m.lhs) : NULL;
  int64_t c;
  if (!lv || lv->kind != ND_VAR || !ir_is_ssa_var(lv->m.var) || !is_integer(lv->m.var->ty) ||
      lv->m.var->ty->kind == TY_BITINT)
    return NULL;
  Node *r = n->m.rhs;
  if (n->kind == ND_ASSIGN) {
    r = ir_strip_cast(r);
    Node *l = r && r->kind == ND_DIV ? ir_strip_cast(r->m.lhs) : NULL;
    if (!l || l->kind != ND_VAR || l->m.var != lv->m.var)
      return NULL;
    r = r->m.rhs;
  } else if (n->arith_kind != ND_DIV) {
    return NULL;
  }
  return ir_const_node(r, &c) && c > 2 && c < 32768 && (c & (c - 1)) ? lv->m.var : NULL;
}

// 式 n が変数 var を使うか
static bool ir_uses_var(Node *n, Obj *var) {
  if (!n || n->kind == ND_NUM)
    return false;
  if (n->kind == ND_VAR)
    return n->m.var == var;
  if (n->kind == ND_COND)
    return true;
  return ir_uses_var(n->m.lhs, var) || ir_uses_var(n->m.rhs, var);
}

// while (v) { …; v /= 10; } の形（条件が v を見て、本体の文か増やす式が v を定数で割る）を、2 回分ずつ回す（2026-12-23）:
//   while (条件) { 本体; if (!条件) break; 本体 }
// 2 回目の割り算は (v / 10) / 10 = v / 100 になり（ir_div_chain）、1 回目の答えを待たずに始められる。関数を呼ぶ本体は
// しない（呼び出しの時間のほうが大きい）。first なら条件を先に調べる（while・for）、そうでなければ do
static bool ir_div_has_call(Node *n) {
  if (!n)
    return false;
  switch (n->kind) {
  case ND_FUNCALL: case ND_RETURN:
    return true;
  case ND_NUM: case ND_VAR: case ND_NULL_EXPR: case ND_NULL_STMT: case ND_BREAK: case ND_CONT:
    return false;
  case ND_COND: case ND_IF:
    return ir_div_has_call(n->ctrl.cond) || ir_div_has_call(n->ctrl.then) || ir_div_has_call(n->ctrl.els);
  case ND_BLOCK:
    for (Node *c = n->blk.body; c; c = c->next)
      if (ir_div_has_call(c))
        return true;
    return false;
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_RBIT: case ND_CLZ: case ND_NOT: case ND_CAST: case ND_DEREF:
  case ND_MEMBER: case ND_ADDR: case ND_EXPR_STMT:
    return ir_div_has_call(n->m.lhs);
  default:
    return ir_div_has_call(n->m.lhs) || ir_div_has_call(n->m.rhs);
  }
}

bool ir_unroll_div(Node *node, bool first) {
  Node *cond = node->ctrl.cond, *body = node->ctrl.then;
  if (!cond || !body)
    return false;
  Obj *v = node->ctrl.for_inc ? ir_div_step(node->ctrl.for_inc) : NULL;
  for (Node *c = body->kind == ND_BLOCK ? body->blk.body : body; c && !v; c = body->kind == ND_BLOCK ? c->next : NULL)
    v = ir_div_step(c);
  IrUnroll u = {0};
  if (!v || !ir_dup_ok(cond, &(int){0}) || !ir_uses_var(cond, v) || !ir_unroll_body_ok(body, &u, &(int){0}) ||
      (node->ctrl.for_inc && !ir_dup_ok(node->ctrl.for_inc, &(int){0})) || ir_div_has_call(body))
    return false;
  IrBlock *loop = ir_new_block(), *brk = ir_new_block();
  if (first)
    ir_cond(cond, loop, brk);
  else
    ir_jump(loop);
  ir_cur = loop;
  int from = 0;
  for (int i = 0; i < 2; i++) {
    IrBlock *next = ir_new_block(), *again = i ? loop : ir_new_block();
    ir_unroll_copy(node, brk, next);
    ir_seal(next);
    ir_cur = next;
    ir_cond(cond, again, brk);
    if (i == 0) {
      from = ir_nvals;
      ir_seal(again);
      ir_cur = again;
    }
  }
  ir_dup_range(from, ir_nvals);
  ir_seal(loop);
  ir_seal(brk);
  ir_cur = brk;
  return true;
}

// （V + s）op E の値（V の値は変えない）
static IrInst *ir_unroll_next_cond(Node *node, IrUnroll *u) {
  IrInst *v = ir_read_var(u->var, ir_cur);
  IrInst *v2 = ir_normalize(ir_bin(IR_ADD, v, ir_const(u->step)), u->var->ty);
  ir_write_var(u->var, ir_cur, v2);
  IrInst *c = ir_expr(node->ctrl.cond);
  ir_write_var(u->var, ir_cur, v);
  return c;
}

void ir_unroll_for(Node *node, IrUnroll *u) {
  IrBlock *chk = ir_new_block(), *loop = ir_new_block(), *rem = ir_new_block();
  IrBlock *brk = ir_new_block();
  ir_cond(node->ctrl.cond, chk, brk);
  int v0 = ir_nvals;
  ir_seal(chk);
  ir_cur = chk;
  ir_branch(ir_unroll_next_cond(node, u), loop, rem);
  // 2 回分
  ir_cur = loop;
  IrBlock *mid = ir_new_block(), *tail = ir_new_block();
  int c1 = ir_nvals;
  ir_unroll_copy(node, brk, mid);
  int c1e = ir_nvals;
  ir_seal(mid);
  ir_cur = mid;
  ir_unroll_copy(node, brk, tail);
  ir_seal(tail);
  ir_cur = tail;
  ir_branch(ir_unroll_next_cond(node, u), loop, rem);
  ir_seal(loop);
  // 残りの 1 回
  ir_seal(rem);
  ir_cur = rem;
  IrBlock *last = ir_new_block();
  ir_cond(node->ctrl.cond, last, brk);
  ir_seal(last);
  ir_cur = last;
  ir_unroll_copy(node, brk, brk);
  ir_seal(brk);
  ir_cur = brk;
  // 最初の条件と 1 つ目の本体のほかは、2 か所目以降に出した分
  ir_dup_range(v0, c1);
  ir_dup_range(c1e, ir_nvals);
}
