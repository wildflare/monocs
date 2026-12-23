// 中間表現: ループの反転・展開、memset・memcpy への置き換え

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
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_NOT: case ND_CAST: case ND_ADDR:
    return ir_dup_ok(n->m.lhs, count);
  case ND_COND:
    return ir_dup_ok(n->ctrl.cond, count) && ir_dup_ok(n->ctrl.then, count) &&
           ir_dup_ok(n->ctrl.els, count);
  default:
    return false;
  }
}

static Node *ir_strip_cast(Node *n) {
  while (n && n->kind == ND_CAST && is_integer(n->ty))
    n = n->m.lhs;
  return n;
}

static bool ir_const_node(Node *n, int64_t *v) {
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
  if (!strcmp(fn->name, "sqrtf") || !strcmp(fn->name, "sqrt") || !strcmp(fn->name, "fabsf") || !strcmp(fn->name, "fabs"))
    return 2;
  if (!fn->is_static || !fn->ir_leaf || fn->ir_size <= 0)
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
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_NOT: case ND_CAST: case ND_DEREF:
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

// 埋めるループ・写すループを memset・memcpy に（2026-12-18。GCC の -ftree-loop-distribute-patterns と同じ考え方）:
//   for (...; V < E; V++) P[V] = C;     → memset(&P[V], C のバイト, (E - V) * 大きさ)、V = E
//   for (...; V < E; V++) P[V] = Q[V];  → memcpy（P と Q が別々の配列の変数のときだけ。重ならない）
// （<= なら E - V + 1、E > V などの向きも）。V は SSA の符号つきの整数（ir_unroll_ok と同じ条件）、増やす量は 1。
// 番地は V について 1 次の式（V の係数が要素の大きさ）で、ほかの部分はループの中で変わらないもの（定数、SSA の
// 局所変数、配列の番地）だけ。memset・memcpy を定義している翻訳単位（C ライブラリの中など）ではしない
// 番地の式 e の V の係数（バイト）。1 次でない・ループの中で変わりうるなら false。*root は配列の変数（1 つだけなら）
static bool ir_affine(Node *e, Obj *v, int64_t *coef, Obj **root, int *nroot, int depth) {
  if (!e || depth > 16)
    return false;
  int64_t a, b, k;
  switch (e->kind) {
  case ND_NUM:
    if (!is_integer(e->ty))
      return false;
    *coef = 0;
    return true;
  case ND_VAR: {
    Obj *var = e->m.var;
    if (var == v) {
      *coef = 1;
      return true;
    }
    *coef = 0;
    if (var->ty->kind == TY_ARRAY) {    // 配列の「値」は番地（変わらない）
      *root = var;
      ++*nroot;
      return true;
    }
    if (ir_is_ssa_var(var) && is_integer(var->ty))
      return true;                      // ループの中で変わらない添字（ir_unroll_ok が書き換えを調べた変数ではない）
    if (ir_is_ssa_var(var) && var->ty->kind == TY_PTR) {
      ++*nroot;                         // 指す先のわからないポインタ（重ならないとは言えない）
      return true;
    }
    return false;
  }
  case ND_CAST: {
    Type *from = e->m.lhs->ty, *to = e->ty;
    if (!from || (!is_integer(to) && to->kind != TY_PTR) ||
        (!is_integer(from) && from->kind != TY_PTR && from->kind != TY_ARRAY))
      return false;
    if (from->kind != TY_ARRAY && to->size < from->size)
      return false;     // 狭める変換は 1 次の式でなくなる
    if (is_integer(from) && from->kind != TY_PTR && from->size < to->size && !ir_is_signed(from))
      return false;     // 符号なしを広げる（負の値が大きな値になる）は避ける
    return ir_affine(e->m.lhs, v, coef, root, nroot, depth + 1);
  }
  case ND_DEREF:        // 配列の要素が配列（a[y][x] の a[y]）なら、読まずに番地のまま
    if (e->ty->kind != TY_ARRAY)
      return false;
    return ir_affine(e->m.lhs, v, coef, root, nroot, depth + 1);
  case ND_ADDR: {       // &*p は p、&変数 はその変数の番地（変わらない）
    Node *x = e->m.lhs;
    if (x->kind == ND_DEREF)
      return ir_affine(x->m.lhs, v, coef, root, nroot, depth + 1);
    if (x->kind == ND_VAR && x->m.var != v && (x->m.var->ty->kind == TY_ARRAY || !ir_is_ssa_var(x->m.var))) {
      *coef = 0;
      *root = x->m.var;
      ++*nroot;
      return true;
    }
    return false;
  }
  case ND_ADD:
  case ND_SUB:
    if (!ir_affine(e->m.lhs, v, &a, root, nroot, depth + 1) || !ir_affine(e->m.rhs, v, &b, root, nroot, depth + 1))
      return false;
    *coef = e->kind == ND_ADD ? a + b : a - b;
    return true;
  case ND_MUL:
    if (ir_const_node(e->m.rhs, &k)) {
      if (!ir_affine(e->m.lhs, v, &a, root, nroot, depth + 1))
        return false;
    } else if (ir_const_node(e->m.lhs, &k)) {
      if (!ir_affine(e->m.rhs, v, &a, root, nroot, depth + 1))
        return false;
    } else {
      // 変わらないものどうしの掛け算（a[y] の y * 640 の y が SSA の変数でも、定数がどちらかにある）
      return false;
    }
    if (k < -(1 << 20) || k > (1 << 20))
      return false;
    *coef = a * k;
    return true;
  default:
    return false;
  }
}

// 名前の関数を呼ぶ記号（宣言があればそれを使う。この翻訳単位で定義していれば NULL: memset 自身の中など）
static Obj *ir_lib_fn(const char *name) {
  Obj *fn = get_symbol_var(name);
  if (fn)
    return fn->ty->kind == TY_FUNC && !fn->is_definition && !fn->is_static ? fn : NULL;
  fn = calloc(1, sizeof(Obj));
  fn->name = (char *)name;
  fn->ty = func_type(TY_FUNC, pointer_to(ty_void));
  return fn;
}

static void ir_lib_call(Obj *fn, IrInst *a0, IrInst *a1, IrInst *a2) {
  IrInst *in = ir_new(IR_CALL);
  in->argregs = ir_alloc(sizeof(int) * 4);
  in->argtys = ir_alloc(sizeof(Type *) * 4);
  IrInst *args[3] = {a0, a1, a2};
  for (int i = 0; i < 3; i++) {
    in->argregs[i] = i;
    ir_add_arg(in, args[i]);
  }
  in->sym = fn;
  in->size = 8;
  in->sign = false;
  ir_set_class(in, ty_ulong);
  ir_emit(in);
}

bool ir_loop_idiom(Node *node) {
  if (!ir_cur_fn)
    return false;
  static const char *const own[] = {"memset", "memcpy", "memmove", "bzero", "explicit_bzero", "wmemset",
                                    "__memset_chk", "__memcpy_chk"};
  for (size_t i = 0; i < sizeof own / sizeof *own; i++)
    if (!strcmp(ir_cur_fn, own[i]))
      return false;
  IrUnroll u;
  if (!ir_unroll_ok(node, &u) || u.step != 1)
    return false;
  Node *cond = node->ctrl.cond;
  bool incl = cond->kind == ND_LE || cond->kind == ND_GE;
  Node *e = ir_strip_cast(cond->m.lhs);
  if (e && e->kind == ND_VAR && e->m.var == u.var)
    e = ir_strip_cast(cond->m.rhs);
  // 本体: 代入の文 1 つ
  Node *s = node->ctrl.then;
  while (s && s->kind == ND_BLOCK && s->blk.body && !s->blk.body->next && !s->blk.local_labels)
    s = s->blk.body;
  if (!s || s->kind != ND_EXPR_STMT)
    return false;
  Node *as = s->m.lhs;
  while (as && as->kind == ND_CAST && as->ty->kind == TY_VOID)
    as = as->m.lhs;
  if (!as || as->kind != ND_ASSIGN || as->m.lhs->kind != ND_DEREF)
    return false;
  Type *ty = as->m.lhs->ty;
  if ((!is_integer(ty) && ty->kind != TY_PTR) || (ty->qual & (Q_VOLATILE | Q_ATOMIC)) || ty->size > 8)
    return false;
  int64_t coef;
  Obj *droot = NULL, *sroot = NULL;
  int nd = 0, ns = 0;
  Node *daddr = as->m.lhs->m.lhs;
  if (!ir_affine(daddr, u.var, &coef, &droot, &nd, 0) || coef != ty->size)
    return false;
  Node *rhs = as->m.rhs;
  int64_t val = 0;
  Node *saddr = NULL;
  bool fill = is_const_expr(rhs, &val);
  if (!fill) {
    // 写す: 同じ大きさの読み出しで、別々の配列の変数どうし
    Node *r = rhs;
    if (r->kind == ND_CAST && r->ty->size == r->m.lhs->ty->size && is_integer(r->ty) == is_integer(r->m.lhs->ty))
      r = r->m.lhs;
    if (r->kind != ND_DEREF || r->ty->size != ty->size || (r->ty->qual & (Q_VOLATILE | Q_ATOMIC)) ||
        (!is_integer(r->ty) && r->ty->kind != TY_PTR))
      return false;
    saddr = r->m.lhs;
    int64_t sc;
    if (!ir_affine(saddr, u.var, &sc, &sroot, &ns, 0) || sc != ty->size)
      return false;
    if (nd != 1 || ns != 1 || !droot || !sroot || droot == sroot)
      return false;
  } else {
    // 埋める値: どのバイトも同じ（1 バイトの型はどれでも、広い型は 0・-1 など）
    uint64_t x = (uint64_t)val;
    for (int i = 1; i < ty->size; i++)
      if (((x >> (8 * i)) & 0xff) != (x & 0xff))
        return false;
    val = (int64_t)(x & 0xff);
  }
  Obj *fn = ir_lib_fn(fill ? "memset" : "memcpy");
  if (!fn)
    return false;

  IrBlock *doit = ir_new_block(), *done = ir_new_block();
  ir_cond(cond, doit, done);
  ir_seal(doit);
  ir_cur = doit;
  IrInst *dst = ir_expr(daddr);
  IrInst *src = fill ? ir_const(val) : ir_expr(saddr);
  IrInst *vv = ir_cast(ir_read_var(u.var, ir_cur), u.var->ty, ty_long);
  IrInst *ev = ir_cast(ir_expr(e), e->ty, ty_long);
  IrInst *n = ir_binary(ND_SUB, ev, vv, ty_long, ty_long);
  if (incl)
    n = ir_binary(ND_ADD, n, ir_const(1), ty_long, ty_long);
  IrInst *bytes = ty->size == 1 ? n : ir_binary(ND_MUL, n, ir_const(ty->size), ty_long, ty_long);
  ir_lib_call(fn, dst, src, bytes);
  // 終わった後の V（E か E + 1）
  IrInst *fin = ir_expr(e);
  if (incl) {
    fin = ir_binary(ND_ADD, ir_cast(fin, e->ty, ty_long), ir_const(1), ty_long, ty_long);
    fin = ir_cast(fin, ty_long, u.var->ty);
  } else {
    fin = ir_cast(fin, e->ty, u.var->ty);
  }
  ir_write_var(u.var, ir_cur, fin);
  ir_jump(done);
  ir_seal(done);
  ir_cur = done;
  return true;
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
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_NOT: case ND_CAST: case ND_DEREF:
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
