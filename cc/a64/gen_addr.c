// コード生成: アドレス

#include "../gen_int.h"

//
// アドレス
//
static void gen_tls_addr(Obj *var) {
  const char *sym = gen_symbol(var);

  if (opt_femulated_tls) {
    Printftn("adrp x0, :got:\"__emutls_v.%s\"", sym);
    Printftn("ldr x0, [x0, :got_lo12:\"__emutls_v.%s\"]", sym);
    gen_libcall("__emutls_get_address");
    return;
  }
  if (opt_fpic) {
    // TLS ディスクリプタ（AAPCS64 の ELF TLS）。呼び出しが壊すのは x0、x1、x30 だけ
    Printftn("adrp x0, :tlsdesc:\"%s\"", sym);
    Printftn("ldr x1, [x0, :tlsdesc_lo12:\"%s\"]", sym);
    Printftn("add x0, x0, :tlsdesc_lo12:\"%s\"", sym);
    Printftn(".tlsdesccall \"%s\"", sym);
    Printstn("blr x1");
    Printstn("mrs x1, tpidr_el0");
    Printstn("add x0, x1, x0");
    return;
  }
  if (var->is_definition) {
    Printstn("mrs x0, tpidr_el0");
    Printftn("add x0, x0, :tprel_hi12:\"%s\", lsl #12", sym);
    Printftn("add x0, x0, :tprel_lo12_nc:\"%s\"", sym);
    return;
  }
  Printstn("mrs x1, tpidr_el0");
  Printftn("adrp x0, :gottprel:\"%s\"", sym);
  Printftn("ldr x0, [x0, :gottprel_lo12:\"%s\"]", sym);
  Printstn("add x0, x1, x0");
}

static void gen_sym_addr(const char *reg, Obj *var) {
  const char *sym = gen_symbol(var);
  if (use_direct(var)) {
    Printftn("adrp %s, \"%s\"", reg, sym);
    Printftn("add %s, %s, :lo12:\"%s\"", reg, reg, sym);
  } else {
    Printftn("adrp %s, :got:\"%s\"", reg, sym);
    Printftn("ldr %s, [%s, :got_lo12:\"%s\"]", reg, reg, sym);
  }
}

void gen_addr(Node *node) {
  switch (node->kind) {
  case ND_VAR: {
    Obj *var = node->m.var;
    if (var->kind == OBJ_INDIR) {
      char buf[STRBUF_SZ];
      Printftn("ldr x0, %s", mem_op(buf, var->vptr->ofs, var->vptr->ptr, 8, "x17"));
      return;
    }
    if (var->kind == OBJ_LOCAL) {
      pin_var(var);
      add_imm("x0", var->ptr, var->ofs);
      return;
    }
    if (var->kind == OBJ_TLS) {
      gen_tls_addr(var);
      return;
    }
    gen_sym_addr("x0", var);
    return;
  }
  case ND_DEREF:
    gen_expr(node->m.lhs);
    return;
  case ND_CHAIN:
  case ND_COMMA:
    gen_void_expr(node->m.lhs);
    gen_addr(node->m.rhs);
    return;
  case ND_MEMBER:
    gen_addr(node->m.lhs);
    add_imm("x0", "x0", node->m.member->offset);
    return;
  case ND_ASSIGN:
  case ND_COND:
  case ND_CAST:
  case ND_FUNCALL:
  case ND_STMT_EXPR:
    if (node->ty->kind == TY_STRUCT || node->ty->kind == TY_UNION) {
      gen_expr(node);
      return;
    }
  }

  error_tok(node->tok, "not an lvalue");
}

// 局所変数を、アドレスを計算せずにフレームの基準（x29 など）からの位置で直接読み書きできるか
bool is_direct_local(Node *node) {
  if (node->kind != ND_VAR || node->m.var->kind != OBJ_LOCAL)
    return false;
  Type *ty = node->ty;
  if (!is_scalar(ty) || is_bitfield(node) || (ty->qual & Q_ATOMIC) || ty->kind == TY_BITINT)
    return false;
  note_var_use(node->m.var);
  return true;
}

const char *var_reg_name(Obj *var, int sz) {
  TLS static char buf[8];
  if (var->reg >= REG_FP_BASE)
    snprintf(buf, sizeof(buf), "%c%d", sz == 4 ? 's' : 'd', var->reg - REG_FP_BASE);
  else
    snprintf(buf, sizeof(buf), "%c%d", sz == 8 ? 'x' : 'w', var->reg);
  return buf;
}

// 局所変数の値を x0（浮動小数点は v0）に読む
void load_local(Obj *var, Type *ty) {
  if (!var->reg) {
    load_s(ty, var->ofs, var->ptr);
    return;
  }
  if (var->reg >= REG_FP_BASE)
    Printftn("fmov %s, %s", freg(0, ty->size), var_reg_name(var, ty->size));
  else
    Printftn("mov %s, %s", gp_of("x0", ty->size == 8 ? 8 : 4), var_reg_name(var, ty->size));
}

// レジスタ src（x または w）の値を、型 ty の変数のレジスタ reg に入れる。
// メモリに書いて読み直したのと同じ値になるよう、1・2 バイトの型は符号拡張・ゼロ拡張する
void set_var_reg(const char *dst_w, const char *dst_x, Type *ty, const char *src_x) {
  switch (ty->size) {
  case 8:
    Printftn("mov %s, %s", dst_x, src_x);
    return;
  case 4:
    Printftn("mov %s, %s", dst_w, w_of(src_x));
    return;
  case 2:
    Printftn("%s %s, %s", ty->is_unsigned ? "uxth" : "sxth", dst_w, w_of(src_x));
    return;
  case 1:
    Printftn("%s %s, %s", ty->is_unsigned || ty->kind == TY_BOOL ? "uxtb" : "sxtb", dst_w,
             w_of(src_x));
    return;
  }
  internal_error();
}

// x0（浮動小数点は v0）の値を局所変数に書く
void store_local(Obj *var, Type *ty) {
  if (!var->reg) {
    store_s(ty, var->ofs, var->ptr);
    return;
  }
  if (var->reg >= REG_FP_BASE) {
    Printftn("fmov %s, %s", var_reg_name(var, ty->size), freg(0, ty->size));
    return;
  }
  char w[8], x[8];
  snprintf(w, sizeof(w), "w%d", var->reg);
  snprintf(x, sizeof(x), "x%d", var->reg);
  set_var_reg(w, x, ty, "x0");
}

// 右辺を一時スタックを使わずに直接 x1 へ読める（定数か、直接読める整数・ポインタの局所変数）
bool is_simple_gp_operand(Node *node) {
  if (!is_integer(node->ty) && !is_ptr(node->ty) && node->ty->kind != TY_ARRAY)
    return false;
  if (node->ty->kind == TY_BITINT)
    return false;
  if (node->kind == ND_NUM)
    return true;
  // 局所変数の配列（値はアドレス）。配列からポインタへの変換も同じ
  {
    Node *n = node;
    if (n->kind == ND_CAST && is_ptr(n->ty) && n->ty->kind != TY_ARRAY)
      n = n->m.lhs;
    if (n->kind == ND_VAR && n->m.var->kind == OBJ_LOCAL && n->ty->kind == TY_ARRAY)
      return true;
  }
  // 局所変数（VLA 以外）のアドレス
  if (node->kind == ND_ADDR && node->m.lhs->kind == ND_VAR &&
      node->m.lhs->m.var->kind == OBJ_LOCAL && node->m.lhs->ty->kind != TY_VLA)
    return true;
  return is_direct_local(node);
}

// is_simple_gp_operand の値を reg（x1 など）に読む
void load_simple_gp(const char *reg, Node *node) {
  int sz = node->ty->size;
  if (node->kind == ND_NUM) {
    mov_imm(sz == 8 ? reg : w_of(reg), node->num.val);
    return;
  }
  if (node->kind == ND_CAST && node->m.lhs->kind == ND_VAR && node->m.lhs->ty->kind == TY_ARRAY)
    node = node->m.lhs;
  if (node->kind == ND_ADDR || (node->kind == ND_VAR && node->ty->kind == TY_ARRAY)) {
    Obj *var = node->kind == ND_ADDR ? node->m.lhs->m.var : node->m.var;
    pin_var(var);
    add_imm(reg, var->ptr, var->ofs);
    return;
  }
  char buf[STRBUF_SZ];
  Obj *var = node->m.var;
  if (var->reg) {
    Printftn("mov %s, %s", gp_of(reg, sz == 8 ? 8 : 4), var_reg_name(var, sz));
    return;
  }
  Printftn("%s %s, %s", ld_ins(sz, node->ty->is_unsigned), gp_of(reg, sz),
           mem_op(buf, var->ofs, var->ptr, sz, "x17"));
}

// 即値として使える定数か（add・sub・cmp の 12 ビット、シフト量）
bool is_imm12_operand(Node *node, int64_t *val) {
  if (node->kind != ND_NUM || !is_integer(node->ty) || node->ty->kind == TY_BITINT)
    return false;
  *val = node->num.val;
  if (node->ty->size < 8 && !node->ty->is_unsigned)
    *val = (int32_t)*val;
  return *val >= 0 && *val < 4096;
}

// レジスタに置いたポインタ・整数の変数なら、そのレジスタ名
static const char *reg_var_x(Node *node, char *buf) {
  if (node->kind == ND_VAR && node->m.var->reg && node->m.var->reg < REG_FP_BASE &&
      node->ty->size == 8 && is_direct_local(node)) {
    snprintf(buf, 8, "x%d", node->m.var->reg);
    return buf;
  }
  return NULL;
}

// ポインタの足し算 p + i * s を、p と i と s に分ける（s は定数）
static bool split_ptr_add(Node *e, Node **p, Node **i, int64_t *scale) {
  if (e->kind != ND_ADD || !is_ptr(e->ty))
    return false;
  Node *l = e->m.lhs, *r = e->m.rhs;
  if (!is_ptr(l->ty)) {
    Node *t = l;
    l = r;
    r = t;
  }
  if (!is_ptr(l->ty) || is_ptr(r->ty) || !is_integer(r->ty) || r->ty->size != 8)
    return false;
  *p = l;
  if (r->kind == ND_MUL && r->m.rhs->kind == ND_NUM) {
    *i = r->m.lhs;
    *scale = r->m.rhs->num.val;
  } else if (r->kind == ND_MUL && r->m.lhs->kind == ND_NUM) {
    *i = r->m.rhs;
    *scale = r->m.lhs->num.val;
  } else {
    *i = r;
    *scale = 1;
  }
  return true;
}

// 左辺値 node のアドレスを、コードを出さずに求められるか（局所変数か、レジスタのポインタの参照に、
// 定数のオフセットを足したもの）。右辺の計算で壊れないので、代入にも使える
bool addr_nocode(Node *node, Addr *a) {
  switch (node->kind) {
  case ND_VAR: {
    Obj *var = node->m.var;
    if (var->kind != OBJ_LOCAL || node->ty->kind == TY_VLA)
      return false;
    if (reg_analysis)
      var->reg_pinned = true;
    else if (var->reg)
      return false;
    a->base = var->ptr;
    a->ofs = var->ofs;
    a->index = NULL;
    return true;
  }
  case ND_MEMBER:
    if (node->m.member->is_bitfield || !addr_nocode(node->m.lhs, a))
      return false;
    a->ofs += node->m.member->offset;
    return true;
  case ND_DEREF: {
    Node *e = node->m.lhs;
    int64_t c = 0, scale;
    Node *p, *i;
    if (split_ptr_add(e, &p, &i, &scale) && is_const_expr(i, &c)) {
      c *= scale;
      e = p;
    }
    const char *r = reg_var_x(e, a->buf[0]);
    if (!r)
      return false;
    a->base = r;
    a->ofs = c;
    a->index = NULL;
    return true;
  }
  }
  return false;
}

// 読み込みのためにアドレスを求める（x0、x1 を使ってよい）。access は読む大きさ
void gen_load_addr(Node *node, Addr *a, int access) {
  if (addr_nocode(node, a))
    return;
  a->index = NULL;
  a->ofs = 0;
  if (node->kind == ND_MEMBER && !node->m.member->is_bitfield) {
    gen_load_addr(node->m.lhs, a, 0);
    if (a->index) {
      // [base, index] にオフセットは足せないので、アドレスを計算する
      Printftn("add x0, %s, %s, %s #%d", a->base, a->index, a->index[0] == 'w' ? "sxtw" : "lsl",
               a->shift);
      a->base = "x0";
      a->index = NULL;
    }
    a->ofs += node->m.member->offset;
    return;
  }
  if (node->kind == ND_DEREF && access) {
    Node *p, *i;
    int64_t scale;
    if (split_ptr_add(node->m.lhs, &p, &i, &scale) &&
        (scale == 1 || scale == access) && (scale == 1 || scale == 2 || scale == 4 || scale == 8)) {
      int shift = scale == 8 ? 3 : scale == 4 ? 2 : scale == 2 ? 1 : 0;
      int64_t c;
      if (is_const_expr(i, &c)) {
        // 定数の添字
        const char *r = reg_var_x(p, a->buf[0]);
        if (!r) {
          gen_expr(p);
          r = "x0";
        }
        a->base = r;
        a->ofs = c * scale;
        return;
      }
      // 添字: レジスタの int 変数を long にしたものなら、w のまま sxtw で使う
      const char *idx = NULL;
      if (i->kind == ND_CAST && i->m.lhs->kind == ND_VAR && i->m.lhs->m.var->reg &&
          i->m.lhs->m.var->reg < REG_FP_BASE && i->m.lhs->ty->size == 4 &&
          !i->m.lhs->ty->is_unsigned && is_integer(i->m.lhs->ty) && is_direct_local(i->m.lhs)) {
        snprintf(a->buf[1], 8, "w%d", i->m.lhs->m.var->reg);
        idx = a->buf[1];
      } else {
        idx = reg_var_x(i, a->buf[1]);
      }
      const char *base = reg_var_x(p, a->buf[0]);
      if (!base && idx) {
        gen_expr(p);
        base = "x0";
      } else if (base && !idx) {
        gen_expr(i);
        idx = "x0";
      } else if (!base && !idx) {
        gen_expr(p);
        gen_push();
        gen_expr(i);
        base = pop_inreg("x1");
        idx = "x0";
      }
      a->base = base;
      a->index = idx;
      a->shift = shift;
      return;
    }
    const char *r = reg_var_x(node->m.lhs, a->buf[0]);
    if (r) {
      a->base = r;
      return;
    }
  }
  if (node->kind == ND_DEREF) {
    // p + i * s で p が単純（レジスタの変数、局所変数の配列・アドレス）なら、i を x0、p を x1 に置き、
    // 1 命令でアドレスにする（s が 2 のべき乗なら add のシフト、そうでなければ madd）
    Node *p, *i;
    int64_t scale;
    char pb[8];
    if (split_ptr_add(node->m.lhs, &p, &i, &scale) && scale > 0 &&
        (reg_var_x(p, pb) || (is_simple_gp_operand(p) && p->kind != ND_NUM))) {
      gen_expr(i);
      const char *base = reg_var_x(p, a->buf[0]);
      if (!base) {
        load_simple_gp("x1", p);
        base = "x1";
      }
      if (!(scale & (scale - 1)) && scale <= 16) {
        int sh = 0;
        while ((1 << sh) != scale)
          sh++;
        Printftn("add x0, %s, x0, lsl #%d", base, sh);
      } else {
        mov_imm("x16", scale);
        Printftn("madd x0, x0, x16, %s", base);
      }
      a->base = "x0";
      return;
    }
    if (access == 0) {
      const char *r = reg_var_x(node->m.lhs, a->buf[0]);
      if (r) {
        a->base = r;
        return;
      }
    }
    gen_expr(node->m.lhs);
    a->base = "x0";
    return;
  }
  gen_addr(node);
  a->base = "x0";
}

// node（is_plain_access）の値を、a のアドレスから x0（浮動小数点は v0）に読む
void load_addr(Node *node, Addr *a) {
  Type *ty = node->ty;
  if (!a->index) {
    load_s(ty, a->ofs, a->base);
    return;
  }
  char m[64];
  if (a->index[0] == 'w')
    snprintf(m, sizeof(m), "[%s, %s, sxtw #%d]", a->base, a->index, a->shift);
  else
    snprintf(m, sizeof(m), "[%s, %s, lsl #%d]", a->base, a->index, a->shift);
  if (is_flonum(ty))
    Printftn("ldr %s, %s", freg(0, ty->size), m);
  else
    Printftn("%s %s, %s", ld_ins(ty->size, ty->is_unsigned), gp_of("x0", ty->size), m);
}

void gen_load(Node *node) {
  Type *ty = node->ty;
  if (is_scalar(ty)) {
    if (is_bitfield(node)) {
      gen_bitfield_load(node);
      return;
    }
    // 原子的な変数の読み出し（seq_cst）は ldar で行う（LSE 命令は使わない）
    if ((ty->qual & Q_ATOMIC) && ty->kind != TY_BITINT && ty->kind != TY_LDOUBLE) {
      static const char *const ldar[] = {[1] = "ldarb", [2] = "ldarh", [4] = "ldar", [8] = "ldar"};
      if (is_flonum(ty)) {
        Printftn("ldar %s, [x0]", ty->size == 8 ? "x16" : "w16");
        Printftn("fmov %s, %s", freg(0, ty->size), ty->size == 8 ? "x16" : "w16");
        return;
      }
      Printftn("%s %s, [x0]", ldar[ty->size], gp_of("x0", ty->size));
      if (!ty->is_unsigned && ty->size < 4)
        Printftn("%s w0, w0", ty->size == 1 ? "sxtb" : "sxth");
      return;
    }
    load_s(ty, 0, "x0");
    return;
  }

  switch (ty->kind) {
  case TY_ARRAY:
  case TY_STRUCT:
  case TY_UNION:
  case TY_FUNC:
  case TY_VLA:    return;
  }
  internal_error();
}

void gen_store(Node *node, bool is_void) {
  if (is_bitfield(node)) {
    gen_bitfield_store(node, is_void);
    return;
  }
  const char *reg = pop_inreg("x1");
  store_s(node->ty, 0, reg);
}

//
// 型変換
//
void gen_cmp_zero(Node *node, NodeKind kind) {
  if (node->ty->kind == TY_BITINT) {
    gen_expr(node);
    mov_imm("w0", node->ty->bit_cnt);
    Printstn("mov x1, x20");
    gen_bitint_builtin_call2("__slimcc_bitint_to_bool");
    if (kind == ND_EQ)
      Printstn("eor w0, w0, #1");
    return;
  }
  Node zero = {.kind = ND_NUM, .ty = node->ty, .tok = node->tok};
  Node expr = {.kind = kind, .m.lhs = node, .m.rhs = &zero, .tok = node->tok};
  add_type(&expr);
  gen_expr(&expr);
}
