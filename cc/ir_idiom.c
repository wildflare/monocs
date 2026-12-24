// 中間表現: 埋めるループ・写すループを memset・memcpy に

#include "ir_int.h"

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
