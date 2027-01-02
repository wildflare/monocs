// コード生成: 関数呼び出し、可変長引数、alloca

#include "../gen_int.h"

//
// 関数呼び出し
//

// [base + ofs] にある値を、AAPCS64 の割り当てどおりにレジスタへ読み込む
static void place_reg_arg(Obj *var) {
  Type *ty = var->ty;
  ArgInfo ai = gen_classify(ty);
  pin_var(var);
  const char *base = var->ptr;
  int64_t ofs = var->ofs;
  char buf[STRBUF_SZ];

  if (var->pass_by_ref) {
    if (var->arg_reg >= 0) {
      add_imm(xreg[var->arg_reg], base, ofs);
    } else {
      add_imm("x16", base, ofs);
      Printftn("str x16, %s", mem_op(buf, var->stack_offset, "sp", 8, "x17"));
    }
    return;
  }

  switch (ai.cls) {
  case AC_FP:
    Printftn("ldr %s, %s", freg(var->arg_reg, ty->size), mem_op(buf, ofs, base, ty->size, "x17"));
    return;
  case AC_HFA:
    add_imm("x16", base, ofs);
    for (int i = 0; i < ai.nreg; i++)
      Printftn("ldr %s, [x16, #%d]", freg(var->arg_reg + i, ai.elem_sz), i * ai.elem_sz);
    return;
  case AC_GP:
    if (is_gp_ty(ty)) {
      Printftn("%s %s, %s", ld_ins(ty->size, ty->is_unsigned),
               gp_of(xreg[var->arg_reg], ty->size), mem_op(buf, ofs, base, ty->size, "x17"));
      return;
    }
    // 構造体、_BitInt: 8 バイトずつ（端数はちょうどの大きさで）読む
    add_imm("x16", base, ofs);
    for (int i = 0; i < ai.nreg; i++)
      load_gp_exact(xreg[var->arg_reg + i], "x16", i * 8, MIN(8, ty->size - i * 8));
    return;
  }
  internal_error();
}

// 引数の式を、それぞれの一時変数（スタック渡しなら呼び出し時のスタック上）に評価する
static void gen_funcall_stack_args(Obj *var) {
  for (; var; var = var->param_next) {
    if (var->is_zero_sized_arg)
      gen_void_expr(var->arg_expr);
    else if (var->ptr)
      gen_var_assign(var, var->arg_expr);
  }
}

static void gen_funcall_args(Node *node) {
  for (Obj *var = node->call.args; var; var = var->param_next) {
    if (var->is_zero_sized_arg || var->pass_by_stack)
      continue;
    place_reg_arg(var);
  }
}

bool is_setjmp_call(Node *fn) {
  if (fn->kind != ND_VAR)
    return false;
  const char *n = fn->m.var->name;
  if (!n)
    return false;
  // GCC と同じく、前の _ を除いて決まった名前と比べる（前は名前に setjmp を含むかで見ていて、
  // is_setjmp_call を呼ぶ ir_funcall なども setjmp を呼ぶ関数とみなし、今までのコード生成にしていた）
  while (*n == '_')
    n++;
  return !strcmp(n, "setjmp") || !strcmp(n, "sigsetjmp") || !strcmp(n, "savectx") ||
         !strcmp(n, "vfork") || !strcmp(n, "getcontext") || !strcmp(n, "builtin_setjmp");
}

void gen_funcall(Node *node) {
  if (reg_analysis && is_setjmp_call(node->call.expr))
    reg_disable = true;
  int gp = 0, fp = 0;
  int arg_stk_size = calling_convention(node->call.args, &gp, &fp);
  int64_t stk = align_to(arg_stk_size, 16);

  bool use_fn_ptr = !is_direct_fncall(node->call.expr);
  if (use_fn_ptr) {
    gen_expr(node->call.expr);
    gen_push();
  }

  gen_funcall_stack_args(node->call.alloca_args);

  if (stk)
    add_imm("sp", "sp", -stk);

  gen_funcall_stack_args(node->call.args);
  gen_funcall_args(node);

  if (node->call.rtn_buf && is_mem_rtn(node->ty))
    add_imm("x8", node->call.rtn_buf->ptr, node->call.rtn_buf->ofs);

  if (use_fn_ptr) {
    Printftn("blr %s", pop_inreg("x17"));
  } else {
    Obj *fn = node->call.expr->m.var;
    if (use_direct(fn) || opt_use_plt) {
      Printftn("bl \"%s\"", gen_symbol(fn));
    } else {
      Printftn("adrp x17, :got:\"%s\"", gen_symbol(fn));
      Printftn("ldr x17, [x17, :got_lo12:\"%s\"]", gen_symbol(fn));
      Printstn("blr x17");
    }
  }

  clobber_all_regs();

  if (stk)
    add_imm("sp", "sp", stk);
}

// レジスタで返された構造体を、戻り値の領域に書く
void copy_ret_buffer(Obj *var) {
  Type *ty = var->ty;
  ArgInfo ai = gen_classify(ty);
  pin_var(var);
  add_imm("x2", var->ptr, var->ofs);

  if (ai.cls == AC_HFA) {
    for (int i = 0; i < ai.nreg; i++)
      Printftn("str %s, [x2, #%d]", freg(i, ai.elem_sz), i * ai.elem_sz);
    return;
  }
  for (int i = 0; i < ai.nreg; i++)
    store_gp_exact(xreg[i], "x2", i * 8, MIN(8, ty->size - i * 8));
}

// return: [x0] にある構造体を、戻り値のレジスタに読み込む
void copy_struct_reg(void) {
  Type *ty = codegen_fn->ty->return_ty;
  ArgInfo ai = gen_classify(ty);

  if (ai.cls == AC_HFA) {
    for (int i = 0; i < ai.nreg; i++)
      Printftn("ldr %s, [x0, #%d]", freg(i, ai.elem_sz), i * ai.elem_sz);
    return;
  }
  Printstn("mov x16, x0");
  for (int i = 0; i < ai.nreg; i++)
    load_gp_exact(xreg[i], "x16", i * 8, MIN(8, ty->size - i * 8));
}

//
// 可変長引数（AAPCS64 の「Appendix: Variable argument lists」）
//

void gen_va_start(void) {
  // x0 = &ap
  add_imm("x16", x29, va_stack_ofs);
  Printftn("str x16, [x0, #%d]", VA_STACK);
  add_imm("x16", lvar_ptr, va_gr_top_ofs);
  Printftn("str x16, [x0, #%d]", VA_GR_TOP);
  add_imm("x16", lvar_ptr, va_vr_top_ofs);
  Printftn("str x16, [x0, #%d]", VA_VR_TOP);
  mov_imm("w16", -(GP_MAX - MIN(va_gp_named, GP_MAX)) * 8);
  Printftn("str w16, [x0, #%d]", VA_GR_OFFS);
  mov_imm("w16", -(FP_MAX - MIN(va_fp_named, FP_MAX)) * 16);
  Printftn("str w16, [x0, #%d]", VA_VR_OFFS);
}

// x0 = &ap。引数のアドレスを x0 に返す
void gen_va_arg(Node *node) {
  Type *ty = node->ty->base;
  ArgInfo ai = gen_classify(ty);
  int64_t c = count();
  bool use_fp = (ai.cls == AC_FP || ai.cls == AC_HFA);
  bool align16 = ai.cls != AC_REF && ty->align >= 16;
  int nreg = ai.cls == AC_REF ? 1 : ai.nreg;

  int offs_pos = use_fp ? VA_VR_OFFS : VA_GR_OFFS;
  int top_pos = use_fp ? VA_VR_TOP : VA_GR_TOP;
  int step = use_fp ? 16 : 8;

  // レジスタ保存領域から取れるか
  Printftn("ldr w16, [x0, #%d]", offs_pos);
  Printftn("tbz w16, #31, .L.va_stack.%" PRIi64, c);
  if (align16 && !use_fp) {
    Printstn("add w16, w16, #15");
    Printstn("and w16, w16, #-16");
  }
  Printftn("add w17, w16, #%d", nreg * step);
  Printftn("str w17, [x0, #%d]", offs_pos);
  Printstn("cmp w17, #0");
  Printftn("b.gt .L.va_stack.%" PRIi64, c);
  Printftn("ldr x17, [x0, #%d]", top_pos);
  Printstn("add x1, x17, w16, sxtw");

  if (ai.cls == AC_HFA && ai.nreg > 1) {
    // HFA のメンバーは 16 バイトごとに置かれているので、局所変数に詰めてコピーする
    Obj *var = node->m.var;
    pin_var(var);
    add_imm("x2", var->ptr, var->ofs);
    for (int i = 0; i < ai.nreg; i++) {
      Printftn("ldr %s, [x1, #%d]", freg(2, ai.elem_sz), i * 16);
      Printftn("str %s, [x2, #%d]", freg(2, ai.elem_sz), i * ai.elem_sz);
    }
    Printstn("mov x1, x2");
  }
  Printftn("b .L.va_end.%" PRIi64, c);

  // スタックから取る
  Printfsn(".L.va_stack.%" PRIi64 ":", c);
  Printftn("ldr x1, [x0, #%d]", VA_STACK);
  if (align16) {
    Printstn("add x1, x1, #15");
    Printstn("and x1, x1, #-16");
  }
  int64_t stk_sz = ai.cls == AC_REF ? 8 : align_to(ty->size, 8);
  add_imm("x17", "x1", stk_sz);
  Printftn("str x17, [x0, #%d]", VA_STACK);

  Printfsn(".L.va_end.%" PRIi64 ":", c);
  if (ai.cls == AC_REF)
    Printstn("ldr x0, [x1]");
  else
    Printstn("mov x0, x1");
}

//
// alloca、defer
//
void builtin_alloca(Node *node) {
  // x0 = 大きさ
  int align = node->m.var ? MAX(node->m.var->alt_align, 16) : 16;
  int64_t c = count();

  Printstn("mov x17, sp");
  Printstn("sub x16, x17, x0");
  Printftn("and x16, x16, #-%d", align);
  Printstn("mov sp, x16");

  if (node->kind == ND_ALLOCA_ZINIT) {
    Printfsn(".L.alloca.%" PRIi64 ":", c);
    Printstn("cmp x16, x17");
    Printftn("b.hs .L.alloca_end.%" PRIi64, c);
    Printstn("stp xzr, xzr, [x16], #16");
    Printftn("b .L.alloca.%" PRIi64, c);
  } else {
    // ガードページを飛び越えないよう、上から 4KB ごとに触る
    Printfsn(".L.alloca.%" PRIi64 ":", c);
    Printstn("sub x17, x17, #4096");
    Printstn("cmp x17, x16");
    Printftn("b.lo .L.alloca_end.%" PRIi64, c);
    Printstn("ldr xzr, [x17]");
    Printftn("b .L.alloca.%" PRIi64, c);
  }
  Printfsn(".L.alloca_end.%" PRIi64 ":", c);

  if (node->m.var) {
    char buf[STRBUF_SZ];
    Printstn("mov x16, sp");
    Printftn("str x16, %s", mem_op(buf, node->m.var->vptr->ofs, node->m.var->vptr->ptr, 8, "x17"));
  } else {
    Printstn("mov x0, sp");
  }
}
