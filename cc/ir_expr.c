// 中間表現: 式と条件

#include "ir_int.h"

static IrInst *ir_range_check(Node *node);

static IrInst *ir_expr_cas(Node *node) {
  IrInst *in = ir_new(IR_CAS);
  in->a = ir_expr(node->cas.addr);
  in->b = ir_expr(node->cas.old_val);
  in->c = ir_expr(node->cas.new_val);
  in->size = node->cas.addr->ty->base->size;
  return ir_emit(in);
}

static IrInst *ir_expr_exch(Node *node) {
  IrInst *in = ir_new(IR_XCHG);
  in->a = ir_expr(node->m.lhs);
  in->b = ir_expr(node->m.rhs);
  in->size = node->ty->size;
  in->sign = !node->ty->is_unsigned && node->ty->kind != TY_PTR;
  return ir_emit(in);
}

// 初期化の並び
static IrInst *ir_expr_init_seq(Node *node) {
  // 変数全体を 0 にしてから、各要素を代入する（今までのコード生成と同じ）
  IrInst *addr = ir_new(IR_LADDR);
  addr->imm = ir_slot(node->m.var);
  ir_emit(addr);
  Type *pt = ir_struct_ty(node->m.var->ty) ? ir_piece_ty(node->m.var->ty) : NULL;
  if (pt) {
    for (int64_t k = 0; k < node->m.var->ty->size; k += pt->size)
      ir_store_piece(addr, k, ir_fp_ty(pt) ? ir_fzero(pt->size) : ir_const(0), pt);
  } else {
    IrInst *z = ir_new(IR_MEMZERO);
    z->a = addr;
    z->imm = node->m.var->ty->size;
    ir_emit(z);
  }
  for (Node *n = node->m.lhs; n; n = n->next)
    ir_expr(n);
  return ir_const(0);
}

// 代入
static IrInst *ir_expr_assign(Node *node) {
  // 構造体・共用体・配列（局所変数の配列の初期化 char buf[N] = "..." など）は大きさの分を写す
  if (ir_struct_ty(node->m.lhs->ty) || node->m.lhs->ty->kind == TY_ARRAY) {
    IrInst *dst = ir_addr(node->m.lhs);
    IrInst *src = ir_expr(node->m.rhs);
    if (ir_struct_ty(node->m.lhs->ty))
      ir_copy_struct(dst, src, node->m.lhs->ty);
    else
      ir_memcpy(dst, src, node->m.lhs->ty->size);
    return dst;
  }
  if (!ir_value_ty(node->m.lhs->ty))
    ir_unsupported();
  if (ir_is_ssa_node(node->m.lhs)) {
    IrInst *v = ir_expr(node->m.rhs);
    ir_write_var(node->m.lhs->m.var, ir_cur, v);
    return v;
  }
  if (ir_is_bitfield(node->m.lhs)) {
    IrInst *addr = ir_bitfield_unit_addr(node->m.lhs);
    return ir_bitfield_store(node->m.lhs, addr, ir_expr(node->m.rhs));
  }
  IrInst *addr = ir_addr(node->m.lhs);
  IrInst *v = ir_expr(node->m.rhs);
  ir_tag_member(ir_store(addr, v, node->m.lhs->ty), node->m.lhs);
  return v;
}

// 複合代入
static IrInst *ir_expr_arith_assign(Node *node) {
  if (!ir_value_ty(node->m.lhs->ty))
    ir_unsupported();
  IrInst *addr;
  IrInst *cur = ir_read_lvalue(node->m.lhs, &addr);
  IrInst *v = ir_update(node->arith_kind, node->m.lhs->ty, node->m.rhs, cur);
  if (ir_is_bitfield(node->m.lhs))
    return ir_bitfield_store(node->m.lhs, addr, v);
  ir_write_lvalue(node->m.lhs, addr, v);
  return v;
}

// 後置の ++・--
static IrInst *ir_expr_post_incdec(Node *node) {
  if (!ir_value_ty(node->m.lhs->ty))
    ir_unsupported();
  IrInst *addr;
  IrInst *cur = ir_read_lvalue(node->m.lhs, &addr);
  IrInst *v = ir_update(ND_ADD, node->m.lhs->ty, node->m.rhs, cur);
  ir_write_lvalue(node->m.lhs, addr, v);
  return cur;
}

static IrInst *ir_expr_neg(Node *node) {
  if (ir_fp_ty(node->ty)) {
    IrInst *x = ir_expr(node->m.lhs);
    if (x->op == IR_FCONST)     // -0.5 など（符号のビットを反転するだけ）
      return ir_fconst((uint64_t)x->imm ^ 1ULL << (x->fsz * 8 - 1), x->fsz);
    IrInst *in = ir_un(IR_FNEG, x);
    ir_set_class(in, node->ty);
    return in;
  }
  if (!ir_scalar_ty(node->ty))
    ir_unsupported();
  IrInst *neg = ir_un(IR_NEG, ir_expr(node->m.lhs));
  if (node->ty->size == 4) {
    if (ir_is_signed(node->ty))
      neg->nsw = true;
    else
      neg->wform = true;
  }
  return ir_normalize(neg, node->ty);
}

static IrInst *ir_expr_not(Node *node) {
  if (ir_fp_ty(node->m.lhs->ty))
    return ir_fcmp(ir_expr(node->m.lhs), ir_fzero(node->m.lhs->ty->size), CC_EQ);
  if (!ir_scalar_ty(node->m.lhs->ty))
    ir_unsupported();
  IrInst *differs = ir_memcmp_differs(node->m.lhs);
  IrInst *in = ir_bin(IR_CMP, differs ? differs : ir_expr(node->m.lhs), ir_const(0));
  in->cond = CC_EQ;
  return in;
}

// 条件演算子
static IrInst *ir_expr_cond(Node *node) {
  if (node->ty->kind != TY_VOID && !ir_value_ty(node->ty) && !ir_struct_ty(node->ty))
    ir_unsupported();
  int64_t val;
  if (is_const_expr(node->ctrl.cond, &val))
    return ir_expr(val ? node->ctrl.then : node->ctrl.els);
  IrBlock *t = ir_new_block(), *f = ir_new_block(), *end = ir_new_block();
  Obj *tmp = ir_alloc(sizeof(Obj));
  tmp->ty = node->ty;
  ir_cond(node->ctrl.cond, t, f);
  ir_seal(t);
  ir_seal(f);
  ir_cur = t;
  IrInst *tv = ir_expr(node->ctrl.then);
  ir_write_var(tmp, ir_cur, tv);
  ir_jump(end);
  ir_cur = f;
  IrInst *fv = ir_expr(node->ctrl.els);
  ir_write_var(tmp, ir_cur, fv);
  ir_jump(end);
  ir_seal(end);
  ir_cur = end;
  if (node->ty->kind == TY_VOID)
    return ir_const(0);
  return ir_read_var(tmp, end);
}

// 文の式 ({ … })
static IrInst *ir_expr_stmt_expr(Node *node) {
  for (Node *n = node->blk.body; n != node->blk.result; n = n->next)
    ir_stmt(n);
  if (node->blk.result) {
    Node *r = node->blk.result->m.lhs;
    if (r->ty->kind != TY_VOID && !ir_value_ty(r->ty) && !ir_struct_ty(r->ty))
      ir_unsupported();
    return ir_expr(r);
  }
  return ir_const(0);
}

IrInst *ir_expr(Node *node) {
  ir_set_loc(node);
  switch (node->kind) {
  case ND_NULL_EXPR:
    if (ir_null_val)
      return ir_null_val;
    return ir_const(0);
  case ND_UNREACHABLE:
    ir_emit(ir_new(IR_UNREACH));
    return ir_const(0);
  case ND_CAS:
    return ir_expr_cas(node);
  case ND_EXCH:
    return ir_expr_exch(node);
  case ND_INIT_SEQ:
    return ir_expr_init_seq(node);
  case ND_NUM:
    if (ir_fp_ty(node->ty)) {
      FPVal fval = {0};
      eval_fp(node, &fval);
      return ir_fconst(node->ty->size == 4 ? fval.chunk32[0] : fval.chunk[0], node->ty->size);
    }
    if (!ir_scalar_ty(node->ty))
      ir_unsupported();
    return ir_const(eval_sign_extend(node->ty, node->num.val));
  case ND_POS:
    return ir_expr(node->m.lhs);
  case ND_VAR:
    if (ir_is_ssa_node(node))
      return ir_read_var(node->m.var, ir_cur);
    return ir_load(ir_addr(node), node->ty);
  case ND_MEMBER:
    if (ir_is_bitfield(node))
      return ir_bitfield_load(node, ir_bitfield_unit_addr(node));
    return ir_tag_member(ir_load(ir_addr(node), node->ty), node);
  case ND_DEREF:
    return ir_tag_member(ir_load(ir_addr(node), node->ty), node);
  case ND_ADDR:
    return ir_addr(node->m.lhs);
  case ND_ASSIGN:
    return ir_expr_assign(node);
  case ND_ARITH_ASSIGN:
    return ir_expr_arith_assign(node);
  case ND_POST_INCDEC:
    return ir_expr_post_incdec(node);
  case ND_COMMA:
  case ND_CHAIN:
    ir_expr(node->m.lhs);
    return ir_expr(node->m.rhs);
  case ND_CAST:
    return ir_cast(ir_expr(node->m.lhs), node->m.lhs->ty, node->ty);
  case ND_NEG:
    return ir_expr_neg(node);
  case ND_BITNOT:
    if (!ir_scalar_ty(node->ty))
      ir_unsupported();
    IrInst *not = ir_un(IR_NOT, ir_expr(node->m.lhs));
    if (node->ty->size == 4 && !ir_is_signed(node->ty))
      not->wform = true;
    return ir_normalize(not, node->ty);
  case ND_RBIT:
  case ND_CLZ: {
    IrInst *r = ir_un(node->kind == ND_RBIT ? IR_RBIT : IR_CLZ, ir_expr(node->m.lhs));
    r->size = node->m.lhs->ty->size;
    return r;
  }
  case ND_BSWAP: {
    IrInst *r = ir_un(IR_BSWAP, ir_expr(node->m.lhs));
    r->size = node->ty->size;
    return r;   // 上位は 0（rev16・rev w は上位を 0 にする）
  }
  case ND_NOT:
    return ir_expr_not(node);
  case ND_LOGAND:
  case ND_LOGOR: {
    IrInst *rc = ir_range_check(node);
    return rc ? rc : ir_cond_value(node);
  }
  case ND_COND: {
    // c ? 1 : 0 は c の真偽の値、c ? 0 : 1 はその否定（分岐を作らない。2026-12-29）
    int64_t t, f;
    if (ir_scalar_ty(node->ty) && !ir_fp_ty(node->ty) && node->ty->kind != TY_PTR && node->ctrl.then && node->ctrl.els &&
        is_const_expr(node->ctrl.then, &t) && is_const_expr(node->ctrl.els, &f) && (t == 0 || t == 1) && f == 1 - t &&
        ir_value_ty(node->ctrl.cond->ty)) {
      IrInst *v = ir_cast(ir_expr(node->ctrl.cond), node->ctrl.cond->ty, ty_bool);
      if (t)
        return v;
      v = ir_bin(IR_CMP, v, ir_const(0));
      v->cond = CC_EQ;
      return v;
    }
    return ir_expr_cond(node);
  }
  case ND_FUNCALL:
    return ir_funcall(node);
  case ND_VA_ARG:
    return ir_va_arg(node);
  case ND_LABEL_VAL: {
    IrInst *in = ir_new(IR_LABELADDR);
    in->imm = node->jmp.target->lbl.id;
    in->size = 8;
    return ir_emit(in);
  }
  case ND_ALLOCA: {
    IrInst *in = ir_new(IR_ALLOCA);
    in->a = ir_cast(ir_expr(node->m.lhs), node->m.lhs->ty, ty_ulong);
    in->size = 8;
    ir_emit(in);
    return in;
  }
  case ND_CKD_ARITH:
    return ir_ckd_arith(node);
  case ND_VA_COPY:
    ir_memcpy(ir_expr(node->m.lhs), ir_expr(node->m.rhs), 32);
    return ir_const(0);
  case ND_STMT_EXPR:
    return ir_expr_stmt_expr(node);
  default:
    if (node->kind == ND_EQ || node->kind == ND_NE) {
      int64_t zero;
      IrInst *differs = is_const_expr(node->m.rhs, &zero) && !zero ? ir_memcmp_differs(node->m.lhs) : NULL;
      if (differs) {
        IrInst *in = ir_bin(IR_CMP, differs, ir_const(0));
        in->cond = node->kind == ND_EQ ? CC_EQ : CC_NE;
        return in;
      }
    }
    if (ir_is_binary(node->kind)) {
      Type *opty = node->m.lhs->ty;
      if (!ir_value_ty(opty) || !ir_value_ty(node->m.rhs->ty) || !ir_value_ty(node->ty))
        ir_unsupported();
      IrInst *fused = ir_fp_contract(node);
      if (fused)
        return fused;
      IrInst *l = ir_expr(node->m.lhs);
      IrInst *r = ir_expr(node->m.rhs);
      if (node->is_exact && r->op == IR_CONST && r->imm > 0)
        return ir_div_exact(l, (uint64_t)r->imm);
      return ir_binary(node->kind, l, r, opty, node->ty);
    }
    ir_unsupported();
  }
}

// 条件分岐（比較・論理演算は、値を作らずに分岐にする）
// 範囲の確かめ（2026-12-18）: x >= A && x <= B を (unsigned)(x - A) <= B - A の 1 回の比べに（x < A || x > B は
// その否定）。x は同じ式（変数・メンバー・volatile でない *p と、それらの型の変換）で、x を 1 回だけ計算する（副作用が
// ないので、2 回が 1 回になっても同じ）。GCC と同じ。文字の分類（c >= 'a' && c <= 'z'）でよく出る
static bool ir_same_pure(Node *a, Node *b) {
  if (!a || !b || a->kind != b->kind || !a->ty || !b->ty || (a->ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    return false;
  switch (a->kind) {
  case ND_VAR:
    return a->m.var == b->m.var;
  case ND_CAST:
    return a->ty->kind == b->ty->kind && a->ty->size == b->ty->size &&
           ir_is_signed(a->ty) == ir_is_signed(b->ty) && ir_same_pure(a->m.lhs, b->m.lhs);
  case ND_DEREF:
    return ir_same_pure(a->m.lhs, b->m.lhs);
  case ND_MEMBER:
    return a->m.member == b->m.member && !a->m.member->is_bitfield && ir_same_pure(a->m.lhs, b->m.lhs);
  default:
    return false;
  }
}

// 比べ c を x と境界に分ける。下の境界なら *lo、上の境界なら *hi（どちらも含む）。分けられなければ false
static bool ir_bound(Node *c, Node **x, int64_t *k, bool *is_lo) {
  NodeKind kind = c->kind;
  if (kind != ND_LT && kind != ND_LE && kind != ND_GT && kind != ND_GE)
    return false;
  Node *l = c->m.lhs, *r = c->m.rhs;
  if (!l->ty || !ir_scalar_ty(l->ty) || ir_fp_ty(l->ty) || l->ty->kind == TY_PTR || l->ty->size < 4)
    return false;
  int64_t v;
  bool swap = false;
  if (is_const_expr(r, &v)) {
    *x = l;
  } else if (is_const_expr(l, &v)) {
    *x = r;
    swap = true;
  } else {
    return false;
  }
  if (swap)   // K op x を x op' K に
    kind = kind == ND_LT ? ND_GT : kind == ND_LE ? ND_GE : kind == ND_GT ? ND_LT : ND_LE;
  bool sign = ir_is_signed(l->ty);
  int bits = l->ty->size * 8;
  // 型の範囲の端（+1・-1 であふれないか）
  int64_t smin = bits == 64 ? INT64_MIN : -((int64_t)1 << (bits - 1));
  int64_t smax = bits == 64 ? INT64_MAX : ((int64_t)1 << (bits - 1)) - 1;
  uint64_t umax = bits == 64 ? UINT64_MAX : ((uint64_t)1 << bits) - 1;
  if (!sign)
    v = (int64_t)((uint64_t)v & umax);
  switch (kind) {
  case ND_LE: *is_lo = false; *k = v; return true;
  case ND_GE: *is_lo = true; *k = v; return true;
  case ND_LT:
    if (sign ? v == smin : (uint64_t)v == 0)
      return false;
    *is_lo = false; *k = v - 1; return true;
  default:    // ND_GT
    if (sign ? v == smax : (uint64_t)v == umax)
      return false;
    *is_lo = true; *k = v + 1; return true;
  }
}

// node が x の範囲の確かめなら、その比べ（真で範囲の中。negate なら範囲の外）を作る。でなければ NULL
static IrInst *ir_range_check(Node *node) {
  bool negate = node->kind == ND_LOGOR;
  if (node->kind != ND_LOGAND && !negate)
    return NULL;
  Node *x1, *x2;
  int64_t k1, k2;
  bool lo1, lo2;
  if (!ir_bound(node->m.lhs, &x1, &k1, &lo1) || !ir_bound(node->m.rhs, &x2, &k2, &lo2) || lo1 == lo2)
    return NULL;
  if (!ir_same_pure(x1, x2) || x1->ty->size != x2->ty->size || ir_is_signed(x1->ty) != ir_is_signed(x2->ty))
    return NULL;
  // && は lo <= x <= hi。|| は x < A || x > B（= x <= A - 1 と x >= B + 1）なので、外の範囲を中の範囲に直す
  int64_t lo = lo1 ? k1 : k2, hi = lo1 ? k2 : k1;
  bool sign = ir_is_signed(x1->ty);
  if (negate) {
    // x <= hi || x >= lo（hi < lo）の外は [hi + 1, lo - 1]。hi + 1・lo - 1 は ir_bound の確かめで型の範囲の中
    int64_t a = hi + 1, b = lo - 1;
    lo = a;
    hi = b;
  }
  if (sign ? lo > hi : (uint64_t)lo > (uint64_t)hi)
    return NULL;     // 空の範囲（まれ。今までの形に任せる）
  Type *ut = x1->ty->size == 8 ? ty_ulong : ty_uint;
  IrInst *v = ir_expr(x1);
  IrInst *d = ir_binary(ND_SUB, v, ir_const(lo), ut, ut);
  int64_t span = (int64_t)((uint64_t)hi - (uint64_t)lo);
  if (ut->size == 4)
    span = (int64_t)(uint32_t)span;
  return ir_binary(negate ? ND_GT : ND_LE, d, ir_const(span), ut, ty_int);
}

// 真偽を変えない型変換（整数を同じか広い幅に・_Bool に）を除いた式
static Node *ir_cond_strip(Node *n) {
  while (n->kind == ND_CAST) {
    Node *a = n->m.lhs;
    if (!a->ty || !ir_scalar_ty(a->ty) || !ir_scalar_ty(n->ty) || ir_fp_ty(a->ty) || ir_fp_ty(n->ty) ||
        (n->ty->kind != TY_BOOL && n->ty->size < a->ty->size))
      break;
    n = a;
  }
  return n;
}

// 式の値が定数で決まる道があるか（(x = v, 1)・a ? (x = v, 1) : 0 など）
static bool ir_cond_const_arm(Node *n) {
  int64_t v;
  n = ir_cond_strip(n);
  while (n->kind == ND_COMMA || n->kind == ND_CHAIN)
    n = ir_cond_strip(n->m.rhs);
  if (n->kind == ND_COND && n->ctrl.then && n->ctrl.els)
    return ir_cond_const_arm(n->ctrl.then) || ir_cond_const_arm(n->ctrl.els);
  return is_const_expr(n, &v);
}

void ir_cond(Node *node, IrBlock *t, IrBlock *f) {
  int64_t val;
  if (is_const_expr(node, &val)) {
    ir_jump(val ? t : f); // 通らない側は到達しないので出力されない
    return;
  }
  IrInst *rc = ir_range_check(node);
  if (rc) {
    ir_branch(rc, t, f);
    return;
  }
  Node *bare = ir_cond_strip(node);
  if (bare != node) {
    ir_cond(bare, t, f);
    return;
  }
  switch (node->kind) {
  case ND_COMMA:
  case ND_CHAIN:
    ir_expr(node->m.lhs);
    ir_cond(node->m.rhs, t, f);
    return;
  case ND_COND: {
    // a ? (x = v, 1) : 0 は、1・0 を値にして合流させずに、それぞれの道から直接飛ぶ（2026-12-29）。合流させると、x を書いていない
    // 道の古い x まで合流し、使わない値がループをまたいで生き続ける（Lua の足し算などの tonumberns。命令 1 つごとに、小数の
    // 値を 30 個以上写していた）
    if (!node->ctrl.then || !node->ctrl.els || !ir_scalar_ty(node->ty) || !ir_cond_const_arm(node))
      break;
    IrBlock *a = ir_new_block(), *b = ir_new_block();
    ir_cond(node->ctrl.cond, a, b);
    ir_seal(a);
    ir_seal(b);
    ir_cur = a;
    ir_cond(node->ctrl.then, t, f);
    ir_cur = b;
    ir_cond(node->ctrl.els, t, f);
    return;
  }
  case ND_LOGAND: {
    IrBlock *mid = ir_new_block();
    ir_cond(node->m.lhs, mid, f);
    ir_seal(mid);
    ir_cur = mid;
    ir_cond(node->m.rhs, t, f);
    return;
  }
  case ND_LOGOR: {
    IrBlock *mid = ir_new_block();
    ir_cond(node->m.lhs, t, mid);
    ir_seal(mid);
    ir_cur = mid;
    ir_cond(node->m.rhs, t, f);
    return;
  }
  case ND_NOT:
    ir_cond(node->m.lhs, f, t);
    return;
  default:
    break;
  }
  if (ir_fp_ty(node->ty)) {
    ir_branch(ir_fcmp(ir_expr(node), ir_fzero(node->ty->size), CC_NE), t, f);
    return;
  }
  if (!ir_scalar_ty(node->ty))
    ir_unsupported();
  IrInst *differs = ir_memcmp_differs(node);
  ir_branch(differs ? differs : ir_expr(node), t, f);
}
