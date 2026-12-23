// 中間表現: ループのベクトル化の、番地（ループの変数の 1 次式）と、変わらない式

#include "ir_vec_int.h"

static bool ir_vec_is_written(VecPlan *P, Obj *var) {
  if (var == P->var || (var == P->k && !P->kfree))
    return true;
  for (int i = 0; i < P->nwritten; i++)
    if (P->written[i] == var)
      return true;
  return false;
}

// 番地がループの中で変わらない場所か
static bool ir_vec_inv_place(VecPlan *P, Node *lv, int depth) {
  if (depth > 16 || lv->dfr_from || lv->dfr_dest || (lv->ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    return false;
  switch (lv->kind) {
  case ND_VAR:
    return !ir_is_ssa_node(lv) && lv->m.var->kind != OBJ_INDIR && lv->m.var->kind != OBJ_TLS && lv->ty->kind != TY_VLA &&
           lv->ty->kind != TY_FUNC;
  case ND_MEMBER:
    return !lv->m.member->is_bitfield && ir_vec_inv_place(P, lv->m.lhs, depth + 1);
  case ND_DEREF:
    return ir_vec_invariant(P, lv->m.lhs, depth + 1);
  default:
    return false;
  }
}

// 変わらない番地からの読み出し。書き込みと重ならないことは、ループの前に調べる（ir_vec_check_invloads）
static bool ir_vec_inv_load(VecPlan *P, Node *e, int depth) {
  if (e->ty->size > 8 || !ir_vec_inv_place(P, e, depth))
    return false;
  bool k = P->kfree && ir_vec_uses_k(P, e);
  Node **list = k ? P->uniload : P->invload;
  int *n = k ? &P->nuniload : &P->ninvload;
  for (int i = 0; i < *n; i++)
    if (ir_vec_same_expr(list[i], e))
      return true;
  // 条件が成り立つときだけの読み出しは、先にしてはいけない（同じものを必ず読む所がほかにあれば、上で見つかる）
  if (P->incond || P->mask >= 0 || *n == VEC_MAX_INVLOADS || (k && !ir_vec_affine(P, e, 0)))
    return false;
  list[(*n)++] = e;
  return true;
}

// ループの中で値が変わらず、前に 1 回だけ計算してよい式か（副作用がない。メモリの読み出しは P->invload に覚える）
bool ir_vec_invariant(VecPlan *P, Node *e, int depth) {
  if (!e || depth > 16 || e->dfr_from || e->dfr_dest || !e->ty || !ir_value_ty(e->ty) || (e->ty->qual & Q_ATOMIC))
    return false;
  switch (e->kind) {
  case ND_NUM:
    return true;
  case ND_VAR:
    return ir_is_ssa_node(e) ? !ir_vec_is_written(P, e->m.var) : ir_vec_inv_load(P, e, depth);
  case ND_DEREF: case ND_MEMBER:
    return ir_vec_inv_load(P, e, depth);
  case ND_ADDR:
    return ir_vec_inv_place(P, e->m.lhs, depth + 1);
  case ND_CAST:
    if (e->m.lhs->ty->kind == TY_ARRAY)
      return e->ty->kind == TY_PTR && ir_vec_inv_place(P, e->m.lhs, depth + 1);
    return ir_vec_invariant(P, e->m.lhs, depth + 1);
  case ND_POS: case ND_NEG: case ND_BITNOT:
    return ir_vec_invariant(P, e->m.lhs, depth + 1);
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
    return ir_vec_invariant(P, e->m.lhs, depth + 1) && ir_vec_invariant(P, e->m.rhs, depth + 1);
  default:
    return false;
  }
}

// 副作用のない式どうしが同じ形か（同じ文の中で 2 回書いた x[i] も）
bool ir_vec_same_expr(Node *x, Node *y) {
  if (x->kind != y->kind || x->ty->kind != y->ty->kind || x->ty->size != y->ty->size ||
      x->ty->is_unsigned != y->ty->is_unsigned)
    return false;
  switch (x->kind) {
  case ND_NUM:
    return is_integer(x->ty) && x->num.val == y->num.val;
  case ND_VAR:
    return x->m.var == y->m.var;
  case ND_MEMBER:
    return x->m.member == y->m.member && ir_vec_same_expr(x->m.lhs, y->m.lhs);
  case ND_DEREF:
    if (x->ty->qual & (Q_VOLATILE | Q_ATOMIC))
      return false;
    // fallthrough
  case ND_CAST: case ND_POS: case ND_NEG: case ND_BITNOT: case ND_ADDR:
    return ir_vec_same_expr(x->m.lhs, y->m.lhs);
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
    return ir_vec_same_expr(x->m.lhs, y->m.lhs) && ir_vec_same_expr(x->m.rhs, y->m.rhs);
  default:
    return false;
  }
}

static bool ir_vec_same_term(const VecTerm *x, const VecTerm *y) {
  if (x->var || y->var)
    return x->var == y->var && x->is_addr == y->is_addr;
  return ir_vec_same_expr(x->node, y->node);
}

static bool ir_vec_add_term(VecLin *l, VecTerm t) {
  for (int i = 0; i < l->n; i++)
    if (ir_vec_same_term(&l->t[i], &t)) {
      l->t[i].m += t.m;
      if (!l->t[i].m)
        l->t[i] = l->t[--l->n];
      return true;
    }
  if (l->n == VEC_MAX_TERMS)
    return false;
  l->t[l->n++] = t;
  return true;
}

static bool ir_vec_const(Node *n, int64_t *v) {
  while (n->kind == ND_CAST && is_integer(n->ty) && is_integer(n->m.lhs->ty) && n->ty->size >= n->m.lhs->ty->size)
    n = n->m.lhs;
  if (n->kind != ND_NUM || !is_integer(n->ty))
    return false;
  *v = eval_sign_extend(n->ty, n->num.val);
  return *v > -(1 << 28) && *v < (1 << 28);
}

static bool ir_vec_lin_place(VecPlan *P, Node *lv, int64_t m, VecLin *l, int depth);

// 整数・ポインタの式 e の m 倍を l に足す。V の入った 32 ビットの計算は、あふれない（符号つき）ものだけ: 番地では
// 64 ビットに広げて使うので、符号なしで回り込むと 1 次式でなくなる
static bool ir_vec_lin(VecPlan *P, Node *e, int64_t m, VecLin *l, int depth) {
  if (!e || depth > 16 || m > (1LL << 40) || m < -(1LL << 40))
    return false;
  int64_t k;
  if (ir_vec_const(e, &k)) {
    l->k += m * k;
    return true;
  }
  if (e->kind == ND_VAR && ir_is_ssa_node(e)) {
    if (e->m.var == P->var) {
      l->c += m;
      return true;
    }
    if (ir_vec_is_written(P, e->m.var) || (!is_integer(e->ty) && e->ty->kind != TY_PTR))
      return false;
    return ir_vec_add_term(l, (VecTerm){.var = e->m.var, .m = m});
  }
  if (e->ty->kind == TY_ARRAY)      // 配列の「値」は番地
    return ir_vec_lin_place(P, e, m, l, depth + 1);
  bool wraps = is_integer(e->ty) && e->ty->size < 8 && !ir_is_signed(e->ty);
  if (e->kind == ND_ADDR && e->ty->size == 8)
    return ir_vec_lin_place(P, e->m.lhs, m, l, depth + 1);
  if (e->kind == ND_CAST) {
    Node *x = e->m.lhs;
    Type *from = x->ty, *to = e->ty;
    if (from->kind == TY_ARRAY && to->kind == TY_PTR)
      return ir_vec_lin_place(P, x, m, l, depth + 1);
    bool fp = from->kind == TY_PTR, tp = to->kind == TY_PTR;
    if ((fp || is_integer(from)) && (tp || is_integer(to)) && from->kind != TY_BITINT && to->kind != TY_BITINT &&
        to->kind != TY_BOOL) {
      if (from->size == 8 && to->size == 8)
        return ir_vec_lin(P, x, m, l, depth + 1);
      if (from->size == 4 && to->size == 8 &&
          (ir_is_signed(from) || (x->kind == ND_VAR && ir_is_ssa_node(x))))
        return ir_vec_lin(P, x, m, l, depth + 1);
    }
  } else if ((e->kind == ND_ADD || e->kind == ND_SUB) && !wraps && e->ty->size >= 4) {
    VecLin s = *l;
    if (ir_vec_lin(P, e->m.lhs, m, l, depth + 1) &&
        ir_vec_lin(P, e->m.rhs, e->kind == ND_ADD ? m : -m, l, depth + 1))
      return true;
    *l = s;
  } else if (e->kind == ND_MUL && !wraps && e->ty->size >= 4) {
    VecLin s = *l;
    if (ir_vec_const(e->m.rhs, &k) && ir_vec_lin(P, e->m.lhs, m * k, l, depth + 1))
      return true;
    *l = s;
    if (ir_vec_const(e->m.lhs, &k) && ir_vec_lin(P, e->m.rhs, m * k, l, depth + 1))
      return true;
    *l = s;
  }
  // 変わらない式なら、丸ごと 1 つの項に
  if ((!is_integer(e->ty) && e->ty->kind != TY_PTR) || !ir_vec_invariant(P, e, 0))
    return false;
  return ir_vec_add_term(l, (VecTerm){.node = e, .m = m});
}

// 左辺値の番地の m 倍を l に足す
static bool ir_vec_lin_place(VecPlan *P, Node *lv, int64_t m, VecLin *l, int depth) {
  if (depth > 16)
    return false;
  switch (lv->kind) {
  case ND_VAR:
    if (ir_is_ssa_node(lv) || lv->m.var->kind == OBJ_INDIR || lv->m.var->kind == OBJ_TLS ||
        lv->ty->kind == TY_VLA || lv->ty->kind == TY_FUNC)
      return false;
    return ir_vec_add_term(l, (VecTerm){.var = lv->m.var, .is_addr = true, .m = m});
  case ND_DEREF:
    return ir_vec_lin(P, lv->m.lhs, m, l, depth + 1);
  case ND_MEMBER:
    if (lv->m.member->is_bitfield)
      return false;
    l->k += m * lv->m.member->offset;
    return ir_vec_lin_place(P, lv->m.lhs, m, l, depth + 1);
  default:
    return false;
  }
}

bool ir_vec_lin_addr(VecPlan *P, Node *lv, VecLin *l) {
  *l = (VecLin){0};
  return ir_vec_lin_place(P, lv, 1, l, 0);
}

// 定数のほかは同じ番地か（差が x->k - y->k）
bool ir_vec_same_terms(const VecLin *x, const VecLin *y) {
  if (x->c != y->c || x->n != y->n)
    return false;
  for (int i = 0; i < x->n; i++) {
    bool found = false;
    for (int j = 0; j < y->n && !found; j++)
      found = ir_vec_same_term(&x->t[i], &y->t[j]) && x->t[i].m == y->t[j].m;
    if (!found)
      return false;
  }
  return true;
}

// 番地の元の変数（1 つだけで、ほかにポインタがないとき）
static Obj *ir_vec_root(const VecLin *l) {
  Obj *root = NULL;
  for (int i = 0; i < l->n; i++) {
    const VecTerm *t = &l->t[i];
    if (t->var && !t->is_addr && t->var->ty->kind != TY_PTR)
      continue;     // 整数の添字
    if (!t->var && is_integer(t->node->ty))
      continue;     // 整数の式
    if (!t->var)
      return NULL;  // ポインタの読み出し（m->data など）
    if (!t->is_addr || root || t->m != 1)
      return NULL;
    root = t->var;
  }
  return root;
}

// 別々の変数の中か（変数の番地から足し引きした番地は、その変数の中しか指さない。ir_distinct_vars と同じ条件）
bool ir_vec_distinct(const VecLin *x, const VecLin *y) {
  Obj *a = ir_vec_root(x), *b = ir_vec_root(y);
  if (!a || !b || a == b)
    return false;
  if (a->kind == OBJ_LOCAL || b->kind == OBJ_LOCAL)
    return true;
  return !a->is_weak && !b->is_weak && !a->alias_name && !b->alias_name && !a->asm_name && !b->asm_name && a->name &&
         b->name && strcmp(a->name, b->name);
}
