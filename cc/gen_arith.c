// コード生成: 算術演算

#include "gen_int.h"

//
// 算術演算
//
void gen_fp_arith(Node *node) {
  int sz = node->m.lhs->ty->size;
  const char *f0 = freg(0, sz);

  if (node->kind == ND_NEG) {
    gen_expr(node->m.lhs);
    Printftn("fneg %s, %s", f0, f0);
    return;
  }

  // 右辺が直接読める局所変数なら、左辺を d0（s0）に、右辺を d1（s1）に読み、一時スタックを使わない
  if (is_direct_local(node->m.rhs) && is_flonum(node->m.rhs->ty) &&
      node->m.rhs->ty->size == sz) {
    gen_expr(node->m.lhs);
    char buf[STRBUF_SZ];
    Obj *var = node->m.rhs->m.var;
    char f1buf[8];
    const char *f1 = freg(1, sz);
    if (var->reg) {
      snprintf(f1buf, sizeof(f1buf), "%s", var_reg_name(var, sz));
      f1 = f1buf;
    } else {
      Printftn("ldr %s, %s", f1, mem_op(buf, var->ofs, var->ptr, sz, "x17"));
    }
    switch (node->kind) {
    case ND_ADD: Printftn("fadd %s, %s, %s", f0, f0, f1); return;
    case ND_SUB: Printftn("fsub %s, %s, %s", f0, f0, f1); return;
    case ND_MUL: Printftn("fmul %s, %s, %s", f0, f0, f1); return;
    case ND_DIV: Printftn("fdiv %s, %s, %s", f0, f0, f1); return;
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_GT:
    case ND_GE:
      Printftn("fcmp %s, %s", f0, f1);
      Printftn("cset w0, %s", fcmp_cc(node->kind));
      return;
    }
    internal_error();
  }

  gen_expr(node->m.lhs);
  gen_pushf();
  gen_expr(node->m.rhs);
  int r = popf_inreg(1);
  const char *fl = freg(r, sz);

  switch (node->kind) {
  case ND_ADD: Printftn("fadd %s, %s, %s", f0, fl, f0); return;
  case ND_SUB: Printftn("fsub %s, %s, %s", f0, fl, f0); return;
  case ND_MUL: Printftn("fmul %s, %s, %s", f0, fl, f0); return;
  case ND_DIV: Printftn("fdiv %s, %s, %s", f0, fl, f0); return;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
    Printftn("fcmp %s, %s", fl, f0);
    Printftn("cset w0, %s", fcmp_cc(node->kind));
    return;
  }
  internal_error();
}

// long double の演算: 左辺を q0、右辺を q1 にして libgcc の関数を呼ぶ
void gen_f128_arith(Node *node) {
  if (node->kind == ND_NEG) {
    gen_expr(node->m.lhs);
    Printstn("mov x16, v0.d[1]");
    Printstn("eor x16, x16, #0x8000000000000000");
    Printstn("mov v0.d[1], x16");
    return;
  }

  gen_expr(node->m.lhs);
  gen_pushf();
  gen_expr(node->m.rhs);
  gen_popf(2);
  Printstn("mov v1.16b, v0.16b");
  Printstn("mov v0.16b, v2.16b");

  switch (node->kind) {
  case ND_ADD: gen_libcall("__addtf3"); return;
  case ND_SUB: gen_libcall("__subtf3"); return;
  case ND_MUL: gen_libcall("__multf3"); return;
  case ND_DIV: gen_libcall("__divtf3"); return;
  case ND_EQ:
    gen_libcall("__eqtf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, eq");
    return;
  case ND_NE:
    gen_libcall("__netf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, ne");
    return;
  case ND_LT:
    gen_libcall("__lttf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, lt");
    return;
  case ND_LE:
    gen_libcall("__letf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, le");
    return;
  case ND_GT:
    gen_libcall("__gttf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, gt");
    return;
  case ND_GE:
    gen_libcall("__getf2");
    Printstn("cmp w0, #0");
    Printstn("cset w0, ge");
    return;
  }
  internal_error();
}

void gen_bitint_arith(Node *node) {
  Type *ty = node->m.lhs->ty;
  tmpbuf(ty->size);

  switch (node->kind) {
  case ND_NEG:
  case ND_BITNOT:
    gen_expr(node->m.lhs);
    mov_imm("w0", ty->bit_cnt);
    Printstn("mov x1, x20");
    gen_bitint_builtin_call(node->kind);
    return;
  }

  gen_expr(node->m.lhs);
  push_bitint(ty->size);
  gen_expr(node->m.rhs);

  // シフト量（右辺）は整数として w0 にある
  if (node->kind == ND_SHL || node->kind == ND_SHR || node->kind == ND_SAR)
    Printstn("mov w3, w0");

  int pos = pop_bitint(ty->size);
  mov_imm("w0", ty->bit_cnt);
  add_imm("x1", lvar_ptr, pos);
  Printstn("mov x2, x20");

  switch (node->kind) {
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
    gen_bitint_builtin_call(node->kind);
    return;
  case ND_DIV:
  case ND_REM:
    mov_imm("w3", ty->is_unsigned);
    mov_imm("w4", node->kind == ND_DIV);
    gen_bitint_builtin_call(node->kind);
    return;
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    if (node->kind != ND_SHL)
      mov_imm("w4", ty->is_unsigned);
    gen_bitint_builtin_call(node->kind);
    return;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: {
    mov_imm("w3", ty->is_unsigned);
    gen_bitint_builtin_call2("__slimcc_bitint_cmp");

    // __slimcc_bitint_cmp の戻り値: 0 = 等しい、1 = 左辺が小さい、2 = 左辺が大きい
    NodeKind kind;
    int val;
    switch (node->kind) {
    case ND_EQ: val = 0, kind = ND_EQ; break;
    case ND_NE: val = 0, kind = ND_NE; break;
    case ND_LT: val = 1, kind = ND_EQ; break;
    case ND_LE: val = 2, kind = ND_NE; break;
    case ND_GT: val = 2, kind = ND_EQ; break;
    case ND_GE: val = 1, kind = ND_NE; break;
    default:    internal_error();
    }
    Printftn("cmp w0, #%d", val);
    Printftn("cset w0, %s", cmp_cc(kind, false));
    return;
  }
  }
  internal_error();
}

void gen_gp_arith(Node *node) {
  int sz = node->ty->size == 8 || node->ty->base ? 8 : 4;
  const char *a = gp_of("x0", sz);

  switch (node->kind) {
  case ND_NEG:
    gen_expr(node->m.lhs);
    Printftn("neg %s, %s", a, a);
    return;
  case ND_BITNOT:
    gen_expr(node->m.lhs);
    Printstn("mvn x0, x0");
    return;
  case ND_BSWAP:   // 上位は 0（size 2 の入力は上位が 0）
    gen_expr(node->m.lhs);
    if (node->ty->size == 8)
      Printstn("rev x0, x0");
    else if (node->ty->size == 4)
      Printstn("rev w0, w0");
    else
      Printstn("rev16 w0, w0");
    return;
  }

  // 比較は左辺の型の大きさで行う
  int opsz = is_cmp(node) ? (node->m.lhs->ty->size == 8 || node->m.lhs->ty->base ? 8 : 4) : sz;

  // 交換できる演算で左辺だけが単純なら、左右を入れ替える
  Node swapped;
  switch (node->kind) {
  case ND_ADD:
  case ND_MUL:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_EQ:
  case ND_NE:
    if (is_simple_gp_operand(node->m.lhs) && !is_simple_gp_operand(node->m.rhs) &&
        node->m.lhs->ty->size == node->m.rhs->ty->size) {
      swapped = *node;
      swapped.m.lhs = node->m.rhs;
      swapped.m.rhs = node->m.lhs;
      node = &swapped;
    }
  }

  // 右辺が単純なら、左辺を x0 に、右辺を x1 に（または即値で）置き、一時スタックを使わない
  if (is_simple_gp_operand(node->m.rhs)) {
    char lbuf[8];
    const char *ls = gen_lhs_operand(node->m.lhs, opsz, lbuf);
    a = gp_of("x0", opsz);
    int64_t imm;
    bool small = is_imm12_operand(node->m.rhs, &imm);
    char immbuf[32];
    snprintf(immbuf, sizeof(immbuf), "#%" PRIi64, imm);
    const char *r = immbuf;
    switch (node->kind) {
    case ND_ADD:
    case ND_SUB:
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_GT:
    case ND_GE:
      break;
    case ND_SHL:
    case ND_SHR:
    case ND_SAR:
      small = small && imm < opsz * 8;
      break;
    default:
      small = false;
    }
    // 2 のべき乗の掛け算はシフトにする
    if (node->kind == ND_MUL && node->m.rhs->kind == ND_NUM) {
      uint64_t v = opsz == 8 ? (uint64_t)node->m.rhs->num.val : (uint32_t)node->m.rhs->num.val;
      if (v && !(v & (v - 1))) {
        int sh = 0;
        while ((1ULL << sh) != v)
          sh++;
        if (sh)
          Printftn("lsl %s, %s, #%d", a, ls, sh);
        else if (strcmp(ls, a))
          Printftn("mov %s, %s", a, ls);
        return;
      }
    }
    char regbuf[8];
    if (!small && node->m.rhs->kind == ND_VAR && node->m.rhs->m.var->reg) {
      // レジスタに置いた変数は、そのまま使う
      snprintf(regbuf, sizeof(regbuf), "%s", var_reg_name(node->m.rhs->m.var, opsz));
      r = regbuf;
    } else if (!small) {
      load_simple_gp("x1", node->m.rhs);
      r = gp_of("x1", opsz);
    }
    bool is_unsigned = node->ty->is_unsigned;
    switch (node->kind) {
    case ND_ADD:    Printftn("add %s, %s, %s", a, ls, r); return;
    case ND_SUB:    Printftn("sub %s, %s, %s", a, ls, r); return;
    case ND_MUL:    Printftn("mul %s, %s, %s", a, ls, r); return;
    case ND_DIV:    Printftn("%s %s, %s, %s", is_unsigned ? "udiv" : "sdiv", a, ls, r); return;
    case ND_REM: {
      const char *t = gp_of("x16", opsz);
      Printftn("%s %s, %s, %s", is_unsigned ? "udiv" : "sdiv", t, ls, r);
      Printftn("msub %s, %s, %s, %s", a, t, r, ls);
      return;
    }
    case ND_BITAND: Printftn("and %s, %s, %s", a, ls, r); return;
    case ND_BITOR:  Printftn("orr %s, %s, %s", a, ls, r); return;
    case ND_BITXOR: Printftn("eor %s, %s, %s", a, ls, r); return;
    case ND_SHL:    Printftn("lsl %s, %s, %s", a, ls, r); return;
    case ND_SHR:    Printftn("lsr %s, %s, %s", a, ls, r); return;
    case ND_SAR:    Printftn("asr %s, %s, %s", a, ls, r); return;
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_GT:
    case ND_GE:
      Printftn("cmp %s, %s", ls, r);
      Printftn("cset w0, %s", cmp_cc(node->kind, node->m.lhs->ty->is_unsigned));
      return;
    }
    internal_error();
  }

  gen_expr(node->m.lhs);
  gen_push();
  gen_expr(node->m.rhs);

  sz = opsz;
  a = gp_of("x0", sz);
  const char *l = gp_of(pop_inreg("x1"), sz);
  bool is_unsigned = node->ty->is_unsigned;

  switch (node->kind) {
  case ND_ADD:    Printftn("add %s, %s, %s", a, l, a); return;
  case ND_SUB:    Printftn("sub %s, %s, %s", a, l, a); return;
  case ND_MUL:    Printftn("mul %s, %s, %s", a, l, a); return;
  case ND_DIV:    Printftn("%s %s, %s, %s", is_unsigned ? "udiv" : "sdiv", a, l, a); return;
  case ND_REM: {
    const char *t = gp_of("x16", sz);
    Printftn("%s %s, %s, %s", is_unsigned ? "udiv" : "sdiv", t, l, a);
    Printftn("msub %s, %s, %s, %s", a, t, a, l);
    return;
  }
  case ND_BITAND: Printftn("and %s, %s, %s", a, l, a); return;
  case ND_BITOR:  Printftn("orr %s, %s, %s", a, l, a); return;
  case ND_BITXOR: Printftn("eor %s, %s, %s", a, l, a); return;
  case ND_SHL:    Printftn("lsl %s, %s, %s", a, l, a); return;
  case ND_SHR:    Printftn("lsr %s, %s, %s", a, l, a); return;
  case ND_SAR:    Printftn("asr %s, %s, %s", a, l, a); return;
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
    Printftn("cmp %s, %s", l, a);
    Printftn("cset w0, %s", cmp_cc(node->kind, node->m.lhs->ty->is_unsigned));
    return;
  }
  internal_error();
}
