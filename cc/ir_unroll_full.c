// 中間表現: 回数の決まった小さなループを全部開く（2026-12-23）
//
//   for (int d = -1; d <= 1; d++) if (d) n += a[x + d];   →   n += a[x - 1]; n += a[x + 1];
//
// 本体を回数だけ並べると、ループの変数が定数になり、条件・添字の計算が畳まれる。周りの 9 マスを見る・3 色や 4×4 の行列を
// 回すループなど。いちばん内側から順に、入れ子も開く（中のループも全部開けるときだけ）。構文の木を調べて決め、ir_unroll_copy で
// 出すので、break・continue もそのまま。計算の順は変わらない（浮動小数点の合計も同じ答え）。

#include "ir_int.h"

#define FULL_TRIPS 8          // 開く回数
#define FULL_SIZE_LOOP 500    // 全部開いた後の節点の数（ほかのループの中）
#define FULL_SIZE 150         // 同（ループの外: 1 回しか通らないなら、開いても得は小さい）

// 初期化の文 n が、変数 var に定数を入れるだけなら、その値
static bool full_init(Node *n, Obj *var, int64_t *v) {
  while (n) {
    if (n->kind == ND_BLOCK && n->blk.body && !n->blk.body->next && !n->blk.local_labels)
      n = n->blk.body;
    else if (n->kind == ND_EXPR_STMT || n->kind == ND_CAST)
      n = n->m.lhs;
    else if ((n->kind == ND_COMMA || n->kind == ND_CHAIN) && n->m.lhs->kind == ND_NULL_EXPR)
      n = n->m.rhs;
    else
      break;
  }
  return n && n->kind == ND_ASSIGN && n->m.lhs->kind == ND_VAR && n->m.lhs->m.var == var && is_integer(n->m.rhs->ty) &&
         is_const_expr(n->m.rhs, v);
}

static bool full_in_type(int64_t v, Type *ty) {
  if (ty->size >= 8)
    return ir_is_signed(ty) || v >= 0;
  int b = ty->size * 8;
  return ir_is_signed(ty) ? v >= -(1LL << (b - 1)) && v < 1LL << (b - 1) : v >= 0 && v < 1LL << b;
}

// 条件 cond（V op 定数、定数 op V）の、V が v のときの値。わからなければ -1
static int full_cond(Node *cond, Obj *var, int64_t v) {
  int k = cond->kind;
  if (k != ND_LT && k != ND_LE && k != ND_GT && k != ND_GE && k != ND_NE)
    return -1;
  int64_t x[2];
  for (int i = 0; i < 2; i++) {
    Node *e = i ? cond->m.rhs : cond->m.lhs;
    if (!is_integer(e->ty) || e->ty->kind == TY_BITINT)
      return -1;
    Type *cty = e->ty;
    while (e->kind == ND_CAST && is_integer(e->ty) && is_integer(e->m.lhs->ty))
      e = e->m.lhs;
    if (e->kind == ND_VAR && e->m.var == var)
      x[i] = v;
    else if (!is_const_expr(i ? cond->m.rhs : cond->m.lhs, &x[i]))
      return -1;
    if (!full_in_type(x[i], cty))     // 比べる型にすると値が変わる
      return -1;
  }
  return k == ND_LT ? x[0] < x[1] : k == ND_LE ? x[0] <= x[1] : k == ND_GT ? x[0] > x[1] : k == ND_GE ? x[0] >= x[1] : x[0] != x[1];
}

// 全部開けるか。*trips は回数、*size は開いた後の節点の数
bool ir_full_ok(Node *node, int *trips, int *size) {
  Node *cond = node->ctrl.cond, *inc = node->ctrl.for_inc;
  IrUnroll u = {.full = true};
  int64_t v;
  if (!cond || !inc || !node->ctrl.then || !node->ctrl.for_init || !ir_loop_step(inc, &u.var, &u.step) ||
      u.var->ty->kind == TY_BITINT || !full_init(node->ctrl.for_init, u.var, &v) || !full_in_type(v, u.var->ty))
    return false;
  for (*trips = 0;; ++*trips) {
    int c = full_cond(cond, u.var, v);
    if (c < 0 || (c && *trips == FULL_TRIPS))
      return false;
    if (!c)
      break;
    v += u.step;
    if (u.step > INT32_MAX || u.step < -INT32_MAX || !full_in_type(v, u.var->ty))
      return false;
  }
  int count = 0;
  if (!ir_unroll_body_ok(node->ctrl.then, &u, &count))
    return false;
  *size = *trips * (count + 2);
  return *size <= FULL_SIZE_LOOP;
}

// 開いたら true（初期化は出してある）
bool ir_unroll_full(Node *node) {
  int trips, size;
  if (!ir_full_ok(node, &trips, &size) || (ir_nloops == 0 && size > FULL_SIZE))
    return false;
  IrBlock *brk = ir_new_block();
  int from = 0;
  for (int i = 0; i < trips; i++) {
    IrBlock *next = ir_new_block();
    ir_unroll_copy(node, brk, next);
    ir_seal(next);
    ir_cur = next;
    if (i == 0)
      from = ir_nvals;
  }
  if (trips > 1 && size <= FULL_SIZE)
    ir_dup_range(from, ir_nvals);     // 小さければ、インライン展開の大きさには 1 回分だけ数える
  ir_jump(brk);
  ir_seal(brk);
  ir_cur = brk;
  return true;
}
