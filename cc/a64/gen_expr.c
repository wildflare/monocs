// コード生成: 式

#include "../gen_int.h"

//
// 式
//

// 値を使わない式のうち、副作用のない部分を省く（x86-64 版の gen_void_expr2 と同じ範囲）。
// 省けたら true
static bool gen_void_expr2(Node *node) {
  switch (node->kind) {
  case ND_NULL_EXPR:
  case ND_LABEL_VAL:
  case ND_VAR:
  case ND_NUM:
    return true;
  case ND_POS:
  case ND_NEG:
  case ND_MEMBER:
  case ND_ADDR:
  case ND_DEREF:
  case ND_NOT:
  case ND_BITNOT:
  case ND_BSWAP:
  case ND_RBIT:
  case ND_CLZ:
  case ND_CAST:
    gen_void_expr(node->m.lhs);
    return true;
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_REM:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
    gen_void_expr(node->m.lhs);
    gen_void_expr(node->m.rhs);
    return true;
  }
  return false;
}

// レジスタに置いた 4・8 バイトの整数・ポインタの変数への「x += 定数」「x -= 定数」「x++」で、
// 結果を使わないときは 1 命令にする
static bool try_reg_update(Node *lhs, NodeKind kind, Node *rhs, bool is_void) {
  if (!is_void || lhs->kind != ND_VAR || !lhs->m.var->reg || lhs->m.var->reg >= REG_FP_BASE)
    return false;
  if (!is_direct_local(lhs) || (kind != ND_ADD && kind != ND_SUB))
    return false;
  int sz = lhs->ty->size;
  if (sz != 4 && sz != 8)
    return false;
  int64_t imm;
  if (!is_imm12_operand(rhs, &imm))
    return false;
  // ポインタの増減の大きさは、構文解析で掛け算済み（rhs は定数）
  const char *r = var_reg_name(lhs->m.var, sz);
  char reg[8];
  snprintf(reg, sizeof(reg), "%s", r);
  Printftn("%s %s, %s, #%" PRIi64, kind == ND_ADD ? "add" : "sub", reg, reg, imm);
  return true;
}

static void gen_expr2(Node *node, bool is_void);

// 定数
static void gen_num(Node *node) {
  if (node->ty->kind == TY_BITINT)
    load_bitint_val(node->ty, node->num.bitint_data);
  else if (is_flonum(node->ty))
    load_fval(node);
  else if (is_integer(node->ty) || is_ptr(node->ty))
    load_val(node->ty, node->num.val);
  else
    internal_error();
}

// 変数・メンバーの読み出し
static void gen_var(Node *node) {
  if (is_direct_local(node)) {
    load_local(node->m.var, node->ty);
    return;
  }
  if (is_plain_access(node)) {
    Addr a;
    gen_load_addr(node, &a, node->ty->size);
    load_addr(node, &a);
    return;
  }
  gen_addr(node);
  gen_load(node);
}

static void gen_deref(Node *node) {
  if (is_plain_access(node)) {
    Addr a;
    gen_load_addr(node, &a, node->ty->size);
    load_addr(node, &a);
    return;
  }
  gen_expr(node->m.lhs);
  gen_load(node);
}

// 代入
static void gen_assign(Node *node, bool is_void) {
  if (is_direct_local(node->m.lhs)) {
    gen_expr(node->m.rhs);
    store_local(node->m.lhs->m.var, node->m.lhs->ty);
    return;
  }
  if (is_plain_access(node->m.lhs)) {
    Addr a;
    if (addr_nocode(node->m.lhs, &a)) {
      gen_expr(node->m.rhs);
      store_s(node->m.lhs->ty, a.ofs, a.base);
      return;
    }
  }
  gen_addr(node->m.lhs);
  gen_push();
  gen_expr(node->m.rhs);
  gen_store(node->m.lhs, is_void);
}

// 複合代入（+= など）
static void gen_arith_assign(Node *node, bool is_void) {
  if (try_reg_update(node->m.lhs, node->arith_kind, node->m.rhs, is_void))
    return;
  if (!is_direct_local(node->m.lhs) && is_plain_access(node->m.lhs)) {
    Addr a;
    if (addr_nocode(node->m.lhs, &a)) {
      load_s(node->m.lhs->ty, a.ofs, a.base);
      gen_expr_null_lhs(node->arith_kind, node->m.lhs->ty, node->m.rhs);
      store_s(node->m.lhs->ty, a.ofs, a.base);
      return;
    }
  }
  if (is_direct_local(node->m.lhs)) {
    Obj *var = node->m.lhs->m.var;
    load_local(var, node->m.lhs->ty);
    gen_expr_null_lhs(node->arith_kind, node->m.lhs->ty, node->m.rhs);
    store_local(var, node->m.lhs->ty);
    return;
  }
  gen_addr(node->m.lhs);
  gen_push();
  gen_load(node->m.lhs);
  gen_expr_null_lhs(node->arith_kind, node->m.lhs->ty, node->m.rhs);
  gen_store(node->m.lhs, is_void);
}

// 後置の ++・--
static void gen_post_incdec(Node *node, bool is_void) {
  if (try_reg_update(node->m.lhs, ND_ADD, node->m.rhs, is_void))
    return;
  if (is_direct_local(node->m.lhs)) {
    Obj *var = node->m.lhs->m.var;
    load_local(var, node->m.lhs->ty);
    push_by_ty(node->m.lhs->ty);
    gen_expr_null_lhs(ND_ADD, node->m.lhs->ty, node->m.rhs);
    store_local(var, node->m.lhs->ty);
    pop_by_ty(node->m.lhs->ty);
    return;
  }
  gen_addr(node->m.lhs);
  Printstn("mov x2, x0");
  gen_load(node->m.lhs);
  push_by_ty(node->m.lhs->ty);
  push_from("x2");
  gen_expr_null_lhs(ND_ADD, node->m.lhs->ty, node->m.rhs);
  gen_store(node->m.lhs, true);
  pop_by_ty(node->m.lhs->ty);
}

// あふれを調べる演算（__builtin_add_overflow など）
static void gen_ckd_arith(Node *node) {
  Type *res_ty = node->m.target->ty->base;
  int32_t chk_bits = res_ty->is_unsigned + bit_size(res_ty);
  int32_t bits = MAX(chk_bits, res_ty->size * 8);
  int32_t l_hdr = ovf_headroom(node->m.lhs->ty, node->arith_kind);
  int32_t r_hdr = ovf_headroom(node->m.rhs->ty, node->arith_kind);
  bits = MAX(bits, l_hdr);
  bits = MAX(bits, r_hdr);
  bits = align_to(bits, 64);
  int32_t sz = bits / 8;
  tmpbuf(sz);

  gen_expr(node->m.target);
  gen_push();
  gen_cast_to_bitint(bits, node->m.lhs);
  push_bitint(sz);
  gen_cast_to_bitint(bits, node->m.rhs);

  int pos = pop_bitint(sz);
  mov_imm("w0", bits);
  add_imm("x1", lvar_ptr, pos);
  Printstn("mov x2, x20");
  gen_bitint_builtin_call(node->arith_kind);

  gen_pop("x3");
  gen_mem_copy("x20", "x3", res_ty->size);

  mov_imm("w0", bits);
  Printstn("mov x1, x20");
  mov_imm("w2", chk_bits);
  mov_imm("w3", res_ty->is_unsigned);
  gen_bitint_builtin_call2("__slimcc_bitint_overflow");
}

// 文の式 ({ … })
static void gen_stmt_expr(Node *node, bool is_void) {
  name_labels(node->blk.local_labels);
  for (Node *n = node->blk.body; n != node->blk.result; n = n->next)
    gen_stmt(n);
  if (node->blk.result)
    gen_expr2(node->blk.result->m.lhs, is_void);
  if (has_defr(node)) {
    push_by_ty(node->ty);
    gen_defr(node);
    pop_by_ty(node->ty);
  }
}

// 条件演算子
static void gen_cond_expr(Node *node, bool is_void) {
  // 条件が定数なら、選ばれる側だけを出す（GCC と同じ。picolibc の fdlibm.h は、選ばれない側に
  // 定義のない関数 __undefined_shift_size の呼び出しを置いている）
  int64_t val;
  if (is_const_expr(node->ctrl.cond, &val)) {
    gen_expr2(val ? node->ctrl.then : node->ctrl.els, is_void);
    return;
  }
  int64_t c = count();
  char else_label[STRBUF_SZ];
  snprintf(else_label, STRBUF_SZ, ".L.else.%" PRIi64, c);

  gen_cond(node->ctrl.cond, false, else_label);
  gen_expr2(node->ctrl.then, is_void);
  Printftn("b .L.end.%" PRIi64, c);
  Printfsn("%s:", else_label);
  gen_expr2(node->ctrl.els, is_void);
  Printfsn(".L.end.%" PRIi64 ":", c);
}

// 関数の呼び出しと、戻り値を式の値の形にすること
static void gen_call_expr(Node *node, bool is_void) {
  gen_funcall(node);
  Type *ty = node->ty;

  if (ty->kind == TY_BITINT) {
    tmpbuf(ty->size);
    if (bitint_rtn_need_copy(ty->bit_cnt)) {
      add_imm("x2", node->call.rtn_buf->ptr, node->call.rtn_buf->ofs);
      gen_mem_copy("x2", "x20", ty->size);
    } else if (ty->bit_cnt > 64) {
      Printstn("stp x0, x1, [x20]");
    } else {
      Printstn("str x0, [x20]");
    }
    return;
  }
  if (is_void)
    return;
  if (is_integer(ty) && ty->size < 4) {
    // 1・2 バイトの戻り値は、上位ビットが不定なので拡張する
    static const char *const ext[2][3] = {{NULL, "sxtb", "sxth"}, {NULL, "uxtb", "uxth"}};
    Printftn("%s w0, w0", ext[ty->is_unsigned][ty->size]);
    return;
  }
  if (ty->kind == TY_BOOL) {
    Printstn("uxtb w0, w0");
    return;
  }
  if (node->call.rtn_buf) {
    if (!is_mem_rtn(ty))
      copy_ret_buffer(node->call.rtn_buf);
    add_imm("x0", node->call.rtn_buf->ptr, node->call.rtn_buf->ofs);
  }
}

static void gen_va_copy(Node *node) {
  gen_expr(node->m.lhs);
  gen_push();
  gen_expr(node->m.rhs);
  const char *reg = pop_inreg("x1");
  gen_mem_copy("x0", reg, 32);
}

static void gen_expr2(Node *node, bool is_void) {
  if (opt_g)
    print_loc(node->tok);
  line_mark(node->tok);

  if (is_void && !(node->ty->qual & (Q_VOLATILE | Q_ATOMIC)))
    if (gen_void_expr2(node))
      return;

  switch (node->kind) {
  case ND_NULL_EXPR:
  case ND_UNREACHABLE: {
    return;
  }
  case ND_NUM:
    gen_num(node);
    return;
  case ND_POS: {
    gen_expr(node->m.lhs);
    return;
  }
  case ND_VAR:
  case ND_MEMBER:
    gen_var(node);
    return;
  case ND_DEREF:
    gen_deref(node);
    return;
  case ND_ADDR: {
    gen_addr(node->m.lhs);
    return;
  }
  case ND_ASSIGN:
    gen_assign(node, is_void);
    return;
  case ND_ARITH_ASSIGN:
    gen_arith_assign(node, is_void);
    return;
  case ND_POST_INCDEC:
    gen_post_incdec(node, is_void);
    return;
  case ND_CKD_ARITH:
    gen_ckd_arith(node);
    return;
  case ND_STMT_EXPR:
    gen_stmt_expr(node, is_void);
    return;
  case ND_CHAIN:
  case ND_COMMA:
    gen_void_expr(node->m.lhs);
    gen_expr2(node->m.rhs, is_void);
    return;
  case ND_CAST: {
    gen_cast(node);
    return;
  }
  case ND_INIT_SEQ:
    pin_var(node->m.var);
    add_imm("x2", node->m.var->ptr, node->m.var->ofs);
    gen_mem_zero("x2", node->m.var->ty->size);
    for (Node *n = node->m.lhs; n; n = n->next)
      gen_void_expr(n);
    return;
  case ND_COND:
    gen_cond_expr(node, is_void);
    return;
  case ND_NOT:
    gen_expr(node->m.lhs);
    Printstn("eor w0, w0, #1");
    return;
  case ND_LOGAND:
  case ND_LOGOR: {
    gen_logical(node, false);
    return;
  }
  case ND_FUNCALL:
    gen_call_expr(node, is_void);
    return;
  case ND_LABEL_VAL: {
    Printftn("adr x0, .L.jmp.%" PRIi64, node->jmp.target->lbl.id);
    return;
  }
  case ND_CAS:
    gen_cas(node);
    return;
  case ND_EXCH:
    gen_exch(node, is_void);
    return;
  case ND_THREAD_FENCE: {
    Printstn("dmb ish");
    return;
  }
  case ND_ALLOCA:
  case ND_ALLOCA_ZINIT:
    gen_expr(node->m.lhs);
    builtin_alloca(node);
    return;
  case ND_FRAME_ADDR:
    // フレームレコード: [x29] = 呼び出し元の x29、[x29 + 8] = 戻り先
    Printstn("mov x0, x29");
    for (int64_t i = 0; i < node->num.val; i++)
      Printstn("ldr x0, [x0]");
    return;
  case ND_RTN_ADDR:
    Printstn("mov x0, x29");
    for (int64_t i = 0; i < node->num.val; i++)
      Printstn("ldr x0, [x0]");
    Printstn("ldr x0, [x0, #8]");
    return;
  case ND_VA_START: {
    gen_expr(node->m.lhs);
    gen_va_start();
    return;
  }
  case ND_VA_COPY:
    gen_va_copy(node);
    return;
  case ND_VA_ARG: {
    gen_expr(node->m.lhs);
    gen_va_arg(node);
    return;
  }
  }

  if (is_int_arith(node) || is_cmp(node)) {
    if (is_gp_ty(node->m.lhs->ty)) {
      gen_gp_arith(node);
      return;
    }
    if (node->m.lhs->ty->kind == TY_BITINT) {
      gen_bitint_arith(node);
      return;
    }
  }

  if (is_fp_arith(node) || is_cmp(node)) {
    switch (node->m.lhs->ty->kind) {
    case TY_FLOAT:
    case TY_DOUBLE:  gen_fp_arith(node); return;
    case TY_LDOUBLE: gen_f128_arith(node); return;
    }
  }

  internal_error();
}

void gen_expr(Node *node) {
  gen_expr2(node, false);
}

void gen_void_expr(Node *node) {
  gen_expr2(node, true);
}
