// 中間表現: 関数呼び出し、インライン展開、組み込みの計算（va_arg・あふれの確かめ）

#include "ir_int.h"

#define IR_INLINE_SIZE 12         // 展開する関数の大きさ（最適化した後の命令の数。30 では .text が 2 割増えて速さは変わらなかった）
#define IR_INLINE_SIZE_LOOP 40    // ループの中から呼ぶ、呼び出しもループも持たない関数（.text は 0.24% 増）

#define IR_INLINE_SIZE_CARG 24    // 引数に定数を渡す static の関数（定数が中で畳まれて小さくなる。2026-12-29。jq の stack_push_block など）
#define IR_INLINE_SIZE_ONCE 80    // ループの中から呼ぶ、呼び出しを持たない static の関数の、最初の 1 か所だけ（ループを持っていてもよい）

// 命令にする数学の関数（2026-12-28 に ceil・floor などを足した）: MK_SQRT・MK_FABS・MK_RND + FR_*。ほかは -1
enum { MK_SQRT, MK_FABS, MK_RND };

int ir_math_kind(Obj *fn) {
  static const char *const tab[] = {[MK_SQRT] = "sqrt", [MK_FABS] = "fabs", [MK_RND + FR_TRUNC] = "trunc", [MK_RND + FR_CEIL] = "ceil",
                                    [MK_RND + FR_FLOOR] = "floor", [MK_RND + FR_ROUND] = "round", [MK_RND + FR_RINT] = "rint",
                                    [MK_RND + FR_NEARBY] = "nearbyint", [MK_RND + FR_EVEN] = "roundeven"};
  if (fn->is_definition || !fn->name || !fn->ty->return_ty)
    return -1;
  int size = fn->ty->return_ty->size;
  if (!ir_fp_ty(fn->ty->return_ty))
    return -1;
  for (int i = 0; i < (int)(sizeof(tab) / sizeof(*tab)); i++) {
    size_t n = strlen(tab[i]);
    if (!strncmp(fn->name, tab[i], n) && !strcmp(fn->name + n, size == 8 ? "" : "f"))
      return i;
  }
  return -1;
}

static IrInst *ir_math_builtin(Node *node) {
  Node *fexpr = node->call.expr;
  if (!is_direct_fncall(fexpr))
    return NULL;
  Obj *fn = fexpr->m.var;
  Obj *arg = node->call.args;
  if (!arg || arg->param_next || !ir_fp_ty(arg->ty) || !ir_fp_ty(node->ty) || arg->ty->size != node->ty->size)
    return NULL;
  int kind = ir_math_kind(fn);
  if (kind < 0)
    return NULL;
  IrInst *v = ir_cast(ir_expr(arg->arg_expr), arg->arg_expr->ty, arg->ty);
  IrInst *in = ir_un(kind == MK_SQRT ? IR_FSQRT : kind == MK_FABS ? IR_FABS : IR_FRND, v);
  ir_has_fsqrt |= kind == MK_SQRT;
  in->fp = true;
  in->fsz = node->ty->size;
  if (kind >= MK_RND)
    in->imm = kind - MK_RND;
  else
    in->sym = fn;
  return in;
}

// ループの中（展開した関数の中ではなく、この関数に書いてあるループ）か
static bool ir_in_loop(void) {
  if (ir_ninlines)
    return false;
  for (int i = 0; i < ir_nloops; i++)
    if (ir_loops[i].node->kind != ND_SWITCH)
      return true;
  return false;
}

// 展開する大きさの上限。ループの中から呼ぶ、呼び出しもループも持たない関数は大きめに（2026-12-23。1 文字を値に直すなど。
// ループを持つ関数は、呼び出しの手間が小さく、展開するとレジスタが足りなくなって遅くなることがある）
static int ir_inline_limit(Obj *fn, Node *call) {
  if (fn->is_always_inline)
    return IR_INLINE_SIZE_ALWAYS;
  int base = IR_INLINE_SIZE;
  int64_t v;
  for (Obj *a = fn->is_static && !ir_ninlines ? call->call.args : NULL; a; a = a->param_next)
    if (a->arg_expr && a->arg_expr->ty && ir_scalar_ty(a->arg_expr->ty) && !ir_fp_ty(a->arg_expr->ty) && is_const_expr(a->arg_expr, &v))
      base = IR_INLINE_SIZE_CARG;
  if (!ir_in_loop())
    return base;
  // 1 か所からしか呼ばれない static の関数は、展開してもコードが増えない（元の関数は出さない。GCC の
  // -finline-functions-called-once）。後で呼ばれるかはまだわからないので、最初の 1 か所だけにする（増えても 1 つ分。2026-12-23）。
  // どの関数が取るかは読む側が決める（once_caller。2027-01-01）
  if (fn->is_static && fn->ir_leaf && fn->once_caller == ir_fn && !fn->ir_once)
    return IR_INLINE_SIZE_ONCE;
  return fn->ir_simple ? IR_INLINE_SIZE_LOOP : base;
}

static bool ir_can_inline(Node *node) {
  Node *fexpr = node->call.expr;
  if (!is_direct_fncall(fexpr) || ir_ninlines == IR_INLINE_DEPTH)
    return false;
  Obj *fn = fexpr->m.var;
  if (!gen_ready(fn) || !fn->ir_inlinable || fn->is_weak || fn->is_noinline)
    return false;
  if (fn->ir_size > ir_inline_limit(fn, node))
    return false;
  for (int i = 0; i < ir_ninlines; i++)
    if (ir_inlines[i].fn == fn)
      return false; // 再帰
  for (Obj *a = node->call.args; a; a = a->param_next)
    if (!ir_value_ty(a->ty) && !ir_struct_ty(a->ty))
      return false;
  if (ir_struct_ty(node->ty) && !node->call.rtn_buf)
    return false;
  return true;
}

static IrInst *ir_inline_call(Node *node) {
  Obj *fn = node->call.expr->m.var;
  if (fn->once_caller == ir_fn && fn->ir_size > (fn->ir_simple ? IR_INLINE_SIZE_LOOP : IR_INLINE_SIZE))
    fn->ir_once = true;
  // 引数は呼び出し側で評価する
  int n = 0;
  for (Obj *a = node->call.args; a; a = a->param_next)
    n++;
  IrInst **vals = ir_alloc(sizeof(IrInst *) * (n + 1));
  n = 0;
  for (Obj *a = node->call.args; a; a = a->param_next, n++)
    vals[n] = ir_struct_ty(a->ty) ? ir_expr(a->arg_expr) // 構造体はアドレス（下で引数の場所に写す）
                                  : ir_cast(ir_expr(a->arg_expr), a->arg_expr->ty, a->ty);

  // 呼ばれる側の変数（SSA にするもの）を加える
  IrSet pinned = {0};
  bool saved_asm = ir_has_asm;
  ir_scan_addr(fn->body, &pinned);
  ir_has_asm = saved_asm;
  ir_collect_vars(fn->ty->scopes, &pinned);

  IrInline *ctx = &ir_inlines[ir_ninlines++];
  ctx->fn = fn;
  ctx->exit = ir_new_block();
  ctx->result = ir_alloc(sizeof(Obj));
  ctx->result->ty = fn->ty->return_ty;
  ctx->label_base = ir_nlabels;
  ctx->rtn_ofs = ir_struct_ty(fn->ty->return_ty) ? ir_slot(node->call.rtn_buf) : 0;

  n = 0;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next, n++) {
    if (ir_struct_ty(p->ty)) {
      ir_copy_struct(ir_laddr(ir_slot(p)), vals[n], p->ty);
      continue;
    }
    IrInst *v = ir_normalize(vals[n], p->ty);
    if (ir_is_ssa_var(p)) {
      ir_write_var(p, ir_cur, v);
    } else {
      IrInst *addr = ir_laddr(ir_slot(p));
      ir_store(addr, v, p->ty);
    }
  }
  ir_stmt(fn->body);
  ir_jump(ctx->exit); // 最後まで来た（戻り値は不定）
  for (int i = ctx->label_base; i < ir_nlabels; i++)
    ir_seal(ir_labels[i].bb);
  ir_nlabels = ctx->label_base;
  ir_seal(ctx->exit);
  ir_cur = ctx->exit;
  Obj *result = ctx->result;
  ir_ninlines--;

  ir_inlined = ir_grow(ir_inlined, &ir_capinlined, ir_ninlined + 1, sizeof(Obj *));
  ir_inlined[ir_ninlined++] = fn;
  if (fn->ty->return_ty->kind == TY_VOID)
    return ir_const(0);
  if (ir_struct_ty(fn->ty->return_ty))
    return ir_laddr(ctx->rtn_ofs);   // ctx は ir_inlines の中（ir_ninlines を戻しても中身はそのまま）
  return ir_read_var(result, ir_cur);
}

IrInst *ir_funcall(Node *node) {
  Node *fexpr = node->call.expr;
  if (node->call.alloca_args)
    ir_unsupported();
  if (is_setjmp_call(fexpr))
    ir_unsupported();
  Type *rty = node->ty;
  bool struct_rtn = ir_struct_ty(rty);
  if (rty->kind != TY_VOID && !ir_value_ty(rty) && !struct_rtn)
    ir_unsupported();
  if (struct_rtn && !node->call.rtn_buf)
    ir_unsupported();
  IrInst *builtin = ir_math_builtin(node);
  if (!builtin)
    builtin = ir_libc_inline(node);
  if (builtin)
    return builtin;
  if (ir_can_inline(node)) {
    ir_report(node->tok, OI_OPTIMIZED | OI_INLINE, "inlined '%s' into '%s'", node->call.expr->m.var->name, ir_fn->name);
    return ir_inline_call(node);
  }
  if (opt_info && is_direct_fncall(node->call.expr))
    ir_report_noinline(node, ir_inline_limit(node->call.expr->m.var, node));
  IrInst *in = ir_new(IR_CALL);
  in->stkargs = align_to(ir_call_stk(node), 16);
  int nargs = 0;
  for (Obj *a = node->call.args; a; a = a->param_next)
    nargs++;
  in->argregs = ir_alloc(sizeof(int) * (4 * nargs + 1));     // 構造体は 4 部品まで（ir_reg_piece_ty）
  in->argtys = ir_alloc(sizeof(Type *) * (4 * nargs + 1));
  for (Obj *a = node->call.args; a; a = a->param_next) {
    if (a->is_zero_sized_arg)
      ir_unsupported();
    IrInst *v = ir_expr(a->arg_expr);
    // スタックで渡すもの（2026-11-21）: 呼ぶ直前に [sp + stack_offset] に書く（IR_CALL の出力）。参照渡しの
    // ポインタがスタックになるときも同じ（値はコピーのアドレス）
    bool on_stack = a->pass_by_stack || a->arg_reg < 0;
    in->argregs[in->nargs] = on_stack ? -1 - a->stack_offset : a->arg_reg;
    if (a->pass_by_ref) {
      // 大きな構造体: コピーを作り、そのアドレスを x レジスタで渡す
      int ofs = ir_slot(a);
      IrInst *copy = ir_laddr(ofs);
      ir_memcpy(copy, v, a->ty->size);
      in->argtys[in->nargs] = NULL;
      ir_add_arg(in, ir_laddr(ofs));
      continue;
    }
    Type *pt = on_stack ? NULL : ir_reg_piece_ty(a->ty);
    if (pt) {
      // 部品に分けて、x（HFA は v）レジスタの値として渡す（SROA。2026-11-21）
      int r0 = a->arg_reg;
      for (int64_t k = 0; k < a->ty->size; k += pt->size) {
        in->argregs[in->nargs] = r0 + (int)(k / pt->size);
        in->argtys[in->nargs] = NULL;
        ir_add_arg(in, ir_load_piece(v, k, pt));
      }
      continue;
    }
    if (ir_struct_ty(a->ty)) {
      ArgInfo ai = gen_classify(a->ty);
      if (ai.cls != AC_GP && ai.cls != AC_HFA)
        ir_unsupported();
      in->argtys[in->nargs] = a->ty; // アドレスから x（HFA なら v）レジスタに読み込む
      ir_add_arg(in, v);
      continue;
    }
    if (!ir_value_ty(a->ty))
      ir_unsupported();
    in->argtys[in->nargs] = NULL;
    if (in->nargs < 64 && !on_stack && a->ty->size == 4 && !ir_fp_ty(a->ty))
      in->imm |= (int64_t)(1ULL << in->nargs);          // 上位 32 ビットは決まっていなくてよい（ir_use_low32）
    ir_add_arg(in, ir_cast(v, a->arg_expr->ty, a->ty));
  }
  if (is_direct_fncall(fexpr))
    in->sym = fexpr->m.var;
  else
    in->a = ir_expr(fexpr);
  Type *rpt = struct_rtn ? ir_reg_piece_ty(rty) : NULL;
  if (rpt) {
    // x0・x1（HFA は v0〜v3）を値として受け取り、戻り値の領域に書く（SROA。2026-11-21）
    in->size = rpt->size;
    in->sign = false;
    ir_set_class(in, rpt);
  } else if (struct_rtn) {
    if (!is_mem_rtn(rty)) {
      ArgInfo ai = gen_classify(rty);
      if (ai.cls != AC_GP && ai.cls != AC_HFA)
        ir_unsupported();
    }
    in->ty = rty;
    in->rtn_slot = ir_slot(node->call.rtn_buf);
    in->size = 0;
  } else {
    in->size = rty->kind == TY_VOID ? 0 : rty->size;
    in->sign = rty->kind != TY_VOID && ir_is_signed(rty);
    ir_set_class(in, rty);
  }
  ir_emit(in);
  if (in->sym && in->sym->is_noreturn) {
    // 戻らない（今までのコード生成と同じく、後ろのコードは出力しない）
    ir_emit(ir_new(IR_UNREACH));
    return ir_const(0);
  }
  if (rpt) {
    IrInst *v[4] = {in};    // 1 つ目は呼び出しの値。残りは、壊れないうちに呼び出しのすぐ後で全部受け取る
    int n = rty->size / rpt->size;
    for (int k = 1; k < n; k++) {
      v[k] = ir_new(IR_X1);
      v[k]->imm = k;
      v[k]->size = rpt->size;
      ir_set_class(v[k], rpt);
      ir_emit(v[k]);
    }
    IrInst *buf = ir_laddr(ir_slot(node->call.rtn_buf));
    for (int k = 0; k < n; k++)
      ir_store_piece(buf, k * rpt->size, v[k], rpt);
    return ir_laddr(ir_slot(node->call.rtn_buf));
  }
  if (struct_rtn)
    return ir_laddr(in->rtn_slot);
  if (rty->kind == TY_BOOL) {
    in->rbool = true;
    return ir_un(IR_BOOL, ir_ext(in, 1, false));
  }
  return in;
}

// 値を 0/1 にする（条件を値として使う）
IrInst *ir_cond_value(Node *node) {
  IrBlock *t = ir_new_block(), *f = ir_new_block(), *end = ir_new_block();
  Obj *tmp = ir_alloc(sizeof(Obj)); // 値を合流させるための変数
  tmp->ty = ty_int;
  ir_cond(node, t, f);
  ir_seal(t);
  ir_seal(f);
  ir_cur = t;
  ir_write_var(tmp, ir_cur, ir_const(1));
  ir_jump(end);
  ir_cur = f;
  ir_write_var(tmp, ir_cur, ir_const(0));
  ir_jump(end);
  ir_seal(end);
  ir_cur = end;
  return ir_read_var(tmp, end);
}

// va_arg(ap, T): 引数の番地（2026-11-15。gen_call.c の gen_va_arg と同じ手順。AAPCS64 の va_list:
// stack・gr_top・vr_top・gr_offs・vr_offs）。それまでは va_arg を使う関数（vfprintf など）は丸ごと
// 今までのコード生成だった
IrInst *ir_va_arg(Node *node) {
  Type *ty = node->ty->base;
  ArgInfo ai = gen_classify(ty);
  bool use_fp = ai.cls == AC_FP || ai.cls == AC_HFA;
  bool align16 = ai.cls != AC_REF && ty->align >= 16;
  int nreg = ai.cls == AC_REF ? 1 : ai.nreg;
  int offs_pos = use_fp ? VA_VR_OFFS : VA_GR_OFFS;
  int top_pos = use_fp ? VA_VR_TOP : VA_GR_TOP;
  int step = use_fp ? 16 : 8;

  IrInst *ap = ir_expr(node->m.lhs);
  IrBlock *regs = ir_new_block(), *regs2 = ir_new_block(), *stk = ir_new_block(), *end = ir_new_block();
  Obj *tmp = ir_alloc(sizeof(Obj));
  tmp->ty = ty_ulong;
  // レジスタ保存領域から取れるか（offs < 0）
  IrInst *offs_addr = ir_bin(IR_ADD, ap, ir_const(offs_pos));
  IrInst *offs = ir_load(offs_addr, ty_int);
  IrInst *c = ir_bin(IR_CMP, offs, ir_const(0));
  c->cond = CC_GE;
  ir_branch(c, stk, regs);
  ir_seal(regs);
  ir_cur = regs;
  if (align16 && !use_fp)
    offs = ir_normalize(ir_bin(IR_AND, ir_bin(IR_ADD, offs, ir_const(15)), ir_const(-16)), ty_int);
  IrInst *noffs = ir_normalize(ir_bin(IR_ADD, offs, ir_const(nreg * step)), ty_int);
  ir_store(offs_addr, noffs, ty_int);
  IrInst *c2 = ir_bin(IR_CMP, noffs, ir_const(0));
  c2->cond = CC_GT;
  ir_branch(c2, stk, regs2);
  ir_seal(regs2);
  ir_seal(stk);
  ir_cur = regs2;
  IrInst *top = ir_load(ir_bin(IR_ADD, ap, ir_const(top_pos)), ty_ulong);
  ir_write_var(tmp, ir_cur, ir_bin(IR_ADD, top, offs));
  ir_jump(end);
  // スタックから取る
  ir_cur = stk;
  IrInst *sp = ir_load(ir_bin(IR_ADD, ap, ir_const(VA_STACK)), ty_ulong);
  if (align16)
    sp = ir_bin(IR_AND, ir_bin(IR_ADD, sp, ir_const(15)), ir_const(-16));
  int64_t stk_sz = ai.cls == AC_REF ? 8 : align_to(ty->size, 8);
  ir_store(ir_bin(IR_ADD, ap, ir_const(VA_STACK)), ir_bin(IR_ADD, sp, ir_const(stk_sz)), ty_ulong);
  ir_write_var(tmp, ir_cur, sp);
  ir_jump(end);
  ir_seal(end);
  ir_cur = end;
  IrInst *addr = ir_read_var(tmp, end);
  if (ai.cls == AC_REF)
    addr = ir_load(addr, ty_ulong);
  return addr;
}

// __builtin_add・sub・mul_overflow（2026-11-15）: 2 つの入力と結果が同じ 32・64 ビットの整数のときだけ
// （ほかは今までのコード生成。_BitInt の実行時関数で計算する）。それまでは、これを使う picolibc の fwrite・
// strtoull などが丸ごと今までのコード生成で、計算も _BitInt の掛け算（遅い）だった
static bool ir_ckd_same(Type *a, Type *b) {
  return is_integer(a) && is_integer(b) && a->kind != TY_BOOL && b->kind != TY_BOOL &&
         a->kind != TY_BITINT && b->kind != TY_BITINT && a->size == b->size &&
         a->is_unsigned == b->is_unsigned && (a->size == 4 || a->size == 8);
}

bool ir_ckd_ok(Node *node) {
  Type *rt = node->m.target->ty->base;
  if (!ir_ckd_same(node->m.lhs->ty, rt) || !ir_ckd_same(node->m.rhs->ty, rt))
    return false;
  int k = node->arith_kind;
  if (k != ND_ADD && k != ND_SUB && k != ND_MUL)
    return false;
  return !(k == ND_MUL && rt->size == 8 && !rt->is_unsigned);  // 64 ビットの符号つきの掛け算は除く
}

static IrInst *ir_cmp(IrInst *a, IrInst *b, int cond) {
  IrInst *c = ir_bin(IR_CMP, a, b);
  c->cond = cond;
  return c;
}

IrInst *ir_ckd_arith(Node *node) {
  Type *rt = node->m.target->ty->base;
  IrInst *dst = ir_expr(node->m.target);
  IrInst *a = ir_expr(node->m.lhs);
  IrInst *b = ir_expr(node->m.rhs);
  int k = node->arith_kind;
  IrOp op = k == ND_ADD ? IR_ADD : k == ND_SUB ? IR_SUB : IR_MUL;
  IrInst *r = ir_bin(op, a, b);
  IrInst *ovf;
  if (rt->size == 4) {
    // 入力は 64 ビットに広げてあるので、64 ビットの結果は正確。32 ビットに収まらなければあふれ
    IrInst *n = ir_normalize(r, rt);
    ovf = ir_cmp(n, r, CC_NE);
    r = n;
  } else if (rt->is_unsigned) {
    if (k == ND_ADD) {
      ovf = ir_cmp(r, a, CC_LO);
    } else if (k == ND_SUB) {
      ovf = ir_cmp(a, b, CC_LO);
    } else {
      // a ≠ 0 かつ r / a ≠ b（a が 0 なら 1 で割る）
      IrInst *az = ir_cmp(a, ir_const(0), CC_EQ);
      IrInst *q = ir_bin(IR_UDIV, r, ir_bin(IR_ADD, a, az));
      ovf = ir_bin(IR_AND, ir_cmp(a, ir_const(0), CC_NE), ir_cmp(q, b, CC_NE));
    }
  } else {
    // 符号つき 64 ビットの足し算・引き算: 符号のビットで調べる
    IrInst *t = k == ND_ADD ? ir_bin(IR_AND, ir_bin(IR_XOR, a, r), ir_bin(IR_XOR, b, r))
                            : ir_bin(IR_AND, ir_bin(IR_XOR, a, b), ir_bin(IR_XOR, a, r));
    ovf = ir_cmp(t, ir_const(0), CC_LT);
  }
  ir_store(dst, r, rt);
  return ovf;
}
