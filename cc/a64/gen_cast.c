// コード生成: 型変換

#include "../gen_int.h"

enum { I8, I16, I32, I64, U8, U16, U32, U64, F32, F64, F128 };

static int getTypeId(Type *ty) {
  switch (ty->kind) {
  case TY_PCHAR:
  case TY_CHAR:     return ty->is_unsigned ? U8 : I8;
  case TY_SHORT:    return ty->is_unsigned ? U16 : I16;
  case TY_INT:      return ty->is_unsigned ? U32 : I32;
  case TY_LONG:
  case TY_LONGLONG: return ty->is_unsigned ? U64 : I64;
  case TY_FLOAT:    return F32;
  case TY_DOUBLE:   return F64;
  case TY_LDOUBLE:  return F128;
  }
  return U64;
}

// 整数どうしの変換。値は w0/x0（1・2 バイトの型は 32 ビットに拡張済み）
static void cast_int(int from, int to) {
  switch (to) {
  case I8:
    if (from != I8)
      Printstn("sxtb w0, w0");
    return;
  case U8:
    if (from != U8)
      Printstn("uxtb w0, w0");
    return;
  case I16:
    if (from != I8 && from != U8 && from != I16)
      Printstn("sxth w0, w0");
    return;
  case U16:
    if (from != U8 && from != U16)
      Printstn("uxth w0, w0");
    return;
  case I32:
  case U32:
    return;
  case I64:
  case U64:
    if (from == I8 || from == I16 || from == I32)
      Printstn("sxtw x0, w0");
    else if (from == U8 || from == U16 || from == U32)
      Printstn("mov w0, w0");
    return;
  }
  internal_error();
}

// long double（IEEE binary128）との変換は libgcc の関数を呼ぶ
static void cast_to_f128(int from) {
  switch (from) {
  case I8:
  case I16:
  case I32: gen_libcall("__floatsitf"); return;
  case U8:
  case U16:
  case U32: gen_libcall("__floatunsitf"); return;
  case I64: gen_libcall("__floatditf"); return;
  case U64: gen_libcall("__floatunditf"); return;
  case F32: gen_libcall("__extendsftf2"); return;
  case F64: gen_libcall("__extenddftf2"); return;
  }
  internal_error();
}

static void cast_from_f128(int to) {
  switch (to) {
  case I8:
  case I16:
  case I32:
  case U8:
  case U16:
    gen_libcall("__fixtfsi");
    cast_int(I32, to);
    return;
  case U32: gen_libcall("__fixunstfsi"); return;
  case I64: gen_libcall("__fixtfdi"); return;
  case U64: gen_libcall("__fixunstfdi"); return;
  case F32: gen_libcall("__trunctfsf2"); return;
  case F64: gen_libcall("__trunctfdf2"); return;
  }
  internal_error();
}

// → _BitInt（結果は [x20] から）
static void cast_to_bitint(Node *node, Type *from_ty, Type *to_ty) {
  tmpbuf(to_ty->size);
  int64_t from_sz;
  if (from_ty->kind == TY_BITINT) {
    if (from_ty->bit_cnt >= to_ty->bit_cnt)
      return;
    from_sz = from_ty->bit_cnt;
  } else if (is_gp_ty(from_ty)) {
    Printstn("str x0, [x20]");
    if (from_ty->size * 8 >= to_ty->bit_cnt)
      return;
    from_sz = from_ty->size * 8;
  } else if (is_flonum(from_ty)) {
    // 浮動小数点 → _BitInt（bitint_builtins の __slimcc_bitint_from_f64。d0 に double。2026-11-20）
    if (from_ty->kind == TY_FLOAT)
      Printstn("fcvt d0, s0");
    else if (from_ty->kind == TY_LDOUBLE)
      cast_from_f128(F64);
    mov_imm("w0", to_ty->bit_cnt);
    Printstn("mov x1, x20");
    mov_imm("w2", to_ty->is_unsigned);
    gen_bitint_builtin_call2("__slimcc_bitint_from_f64");
    return;
  } else {
    error_tok(node->tok, "Unimplemented cast to _BitInt");
  }
  mov_imm("w0", from_sz);
  Printstn("mov x1, x20");
  mov_imm("w2", to_ty->bit_cnt);
  mov_imm("w3", from_ty->is_unsigned);
  gen_bitint_builtin_call2("__slimcc_bitint_sign_ext");
}

// _BitInt（[x20] から）→ 整数・ポインタ・浮動小数点
static void cast_from_bitint(Node *node, Type *from_ty, Type *to_ty) {
  if (is_flonum(to_ty)) {
    // _BitInt → 浮動小数点（bitint_builtins。結果は s0・d0。long double は double から。2026-11-20）
    mov_imm("w0", from_ty->bit_cnt);
    Printstn("mov x1, x20");
    mov_imm("w2", from_ty->is_unsigned);
    gen_bitint_builtin_call2(to_ty->kind == TY_FLOAT ? "__slimcc_bitint_to_f32" : "__slimcc_bitint_to_f64");
    if (to_ty->kind == TY_LDOUBLE)
      cast_to_f128(F64);
    return;
  }

  if (!is_gp_ty(to_ty))
    error_tok(node->tok, "Unimplemented cast from _BitInt");
  Printstn("ldr x0, [x20]");
  int64_t shft = 64 - from_ty->bit_cnt;
  if (shft > 0) {
    Printftn("lsl x0, x0, #%d", (int)shft);
    Printftn("%s x0, x0, #%d", from_ty->is_unsigned ? "lsr" : "asr", (int)shft);
  }
}

static void cast_int_to_fp(int t1, int t2) {
  const char *f = t2 == F64 ? "d0" : "s0";
  switch (t1) {
  case I8:
  case I16:
  case I32: Printftn("scvtf %s, w0", f); return;
  case U8:
  case U16:
  case U32: Printftn("ucvtf %s, w0", f); return;
  case I64: Printftn("scvtf %s, x0", f); return;
  case U64: Printftn("ucvtf %s, x0", f); return;
  }
  internal_error();
}

static void cast_fp_to_int(int t1, int t2) {
  const char *f = t1 == F64 ? "d0" : "s0";
  switch (t2) {
  case I8:
  case I16:
  case I32:
  case U8:
  case U16:
    Printftn("fcvtzs w0, %s", f);
    cast_int(I32, t2);
    return;
  case U32: Printftn("fcvtzu w0, %s", f); return;
  case I64: Printftn("fcvtzs x0, %s", f); return;
  case U64: Printftn("fcvtzu x0, %s", f); return;
  }
  internal_error();
}

// レジスタに置いた 4 バイトの整数の変数を 8 バイトの整数・ポインタにする（配列の添字など）。違えば false
static bool cast_reg_var(Node *node) {
  Node *l = node->m.lhs;
  if (!(l->kind == ND_VAR && l->m.var->reg && l->m.var->reg < REG_FP_BASE && l->ty->size == 4 &&
        is_integer(l->ty) && (is_integer(node->ty) || is_ptr(node->ty)) && node->ty->size == 8 &&
        node->ty->kind != TY_BITINT && is_direct_local(l)))
    return false;
  if (l->ty->is_unsigned)
    Printftn("mov w0, w%d", l->m.var->reg);
  else
    Printftn("sxtw x0, w%d", l->m.var->reg);
  return true;
}

void gen_cast(Node *node) {
  if (node->ty->kind == TY_BOOL) {
    gen_cmp_zero(node->m.lhs, ND_NE);
    return;
  }
  if (cast_reg_var(node))
    return;
  gen_expr(node->m.lhs);

  Type *from_ty = node->m.lhs->ty;
  Type *to_ty = node->ty;

  if (to_ty->kind == TY_VOID)
    return;
  if (to_ty->kind == TY_BITINT) {
    cast_to_bitint(node, from_ty, to_ty);
    return;
  }
  if (from_ty->kind == TY_BITINT) {
    cast_from_bitint(node, from_ty, to_ty);
    return;
  }

  int t1 = getTypeId(from_ty);
  int t2 = getTypeId(to_ty);
  bool from_fp = (t1 == F32 || t1 == F64);
  bool to_fp = (t2 == F32 || t2 == F64);

  if (t1 == t2)
    return;
  if (t2 == F128)
    cast_to_f128(t1);
  else if (t1 == F128)
    cast_from_f128(t2);
  else if (from_fp && to_fp)
    Printftn("%s", t2 == F64 ? "fcvt d0, s0" : "fcvt s0, d0");
  else if (to_fp)
    cast_int_to_fp(t1, t2);
  else if (from_fp)
    cast_fp_to_int(t1, t2);
  else
    cast_int(t1, t2);
}
