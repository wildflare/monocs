// コード生成: 一時スタック（式の途中の値）

#include "../gen_int.h"

#define GP_SLOTS 7
#define FP_SLOTS 8

// 一時スタックのレジスタ（x9〜x15、v16〜v23）
static const int tmpreg[GP_SLOTS] = {9, 10, 11, 12, 13, 14, 15};
static const int tmpfreg[FP_SLOTS] = {16, 17, 18, 19, 20, 21, 22, 23};

//
// 一時スタック
//

static Slot *push_tmpstack(SlotKind kind) {
  if (tmp_stack.depth == tmp_stack.capacity)
    GrowArr(tmp_stack.data, &tmp_stack.capacity);

  long loc = resrvln();
  Slot *sl = &tmp_stack.data[tmp_stack.depth++];
  *sl = (Slot){.kind = kind, .loc = loc};
  return sl;
}

// sz は 8 バイト単位の大きさ
static Slot *pop_tmpstack(int sz) {
  tmp_stack.depth--;

  Slot *sl = &tmp_stack.data[tmp_stack.depth];
  if ((sl->kind == SL_GP && sl->gp_depth >= GP_SLOTS) ||
      (sl->kind == SL_FP && sl->fp_depth >= FP_SLOTS))
    sl->kind = SL_ST;

  if (tmp_stack.depth > 0) {
    Slot *sl2 = &tmp_stack.data[tmp_stack.depth - 1];
    int gp_depth = sl->gp_depth + (sl->kind == SL_GP);
    int fp_depth = sl->fp_depth + (sl->kind == SL_FP);
    int st_depth = sl->st_depth + (sl->kind == SL_ST) * sz;
    sl2->gp_depth = MAX(sl2->gp_depth, gp_depth);
    sl2->fp_depth = MAX(sl2->fp_depth, fp_depth);
    sl2->st_depth = MAX(sl2->st_depth, st_depth);
  }

  if (sl->kind == SL_ST) {
    if (!opt_reuse_stack || codegen_fn->dont_reuse_stk) {
      peak_stk_usage += sz * 8;
      sl->st_ofs = -peak_stk_usage;
    } else {
      int bottom = lvar_stk_sz + (sl->st_depth + sz) * 8;
      peak_stk_usage = MAX(peak_stk_usage, bottom);
      sl->st_ofs = -bottom;
    }
  }
  return sl;
}

void gen_push(void) {
  push_tmpstack(SL_GP);
}

void push_from(const char *reg) {
  Slot *sl = push_tmpstack(SL_GP);
  sl->push_reg = reg;
}

// 一時スタックから値を戻す。値のあるレジスタ名を返す。
// フレームに退避されていたときや must_be_dest のときは dest に読み込む
static const char *pop_gp(const char *dest, bool must_be_dest) {
  Slot *sl = pop_tmpstack(1);
  const char *src = sl->push_reg ? sl->push_reg : "x0";
  char buf[STRBUF_SZ];

  if (sl->kind == SL_GP) {
    const char *r = xreg[tmpreg[sl->gp_depth]];
    insrtln("mov %s, %s", sl->loc, r, src);
    if (!must_be_dest)
      return r;
    Printftn("mov %s, %s", dest, r);
    return dest;
  }
  capture_begin();
  Printftn("str %s, %s", src, mem_op(buf, sl->st_ofs, lvar_ptr, 8, "x16"));
  insert_captured(sl->loc);
  Printftn("ldr %s, %s", dest, mem_op(buf, sl->st_ofs, lvar_ptr, 8, "x16"));
  return dest;
}

const char *pop_inreg(const char *fallback) {
  return pop_gp(fallback, false);
}

void gen_pop(const char *dest) {
  pop_gp(dest, true);
}

void gen_pushf(void) {
  push_tmpstack(SL_FP);
}

// 浮動小数点の値を戻す。値のある v レジスタの番号を返す（全 128 ビットを退避する）
static int pop_fp(int dest, bool must_be_dest) {
  Slot *sl = pop_tmpstack(2);
  char buf[STRBUF_SZ];

  if (sl->kind == SL_FP) {
    int r = tmpfreg[sl->fp_depth];
    insrtln("mov v%d.16b, v0.16b", sl->loc, r);
    if (!must_be_dest)
      return r;
    Printftn("mov v%d.16b, v%d.16b", dest, r);
    return dest;
  }
  capture_begin();
  Printftn("str q0, %s", mem_op(buf, sl->st_ofs, lvar_ptr, 16, "x16"));
  insert_captured(sl->loc);
  Printftn("ldr q%d, %s", dest, mem_op(buf, sl->st_ofs, lvar_ptr, 16, "x16"));
  return dest;
}

int popf_inreg(int fallback) {
  return pop_fp(fallback, false);
}

void gen_popf(int dest) {
  pop_fp(dest, true);
}

// _BitInt の値（BUF の中身）を一時スタックに積む
void push_bitint(int sz) {
  for (int ofs = align_to(sz, 8) - 8; ofs >= 0; ofs -= 8)
    push_tmpstack(SL_ST);
}

// 積んだ _BitInt の値の、フレーム上の位置（lvar_ptr からの位置）を返す
int pop_bitint(int sz) {
  int pos = 0;
  char buf[STRBUF_SZ];
  for (int ofs = align_to(sz, 8) - 8; ofs >= 0; ofs -= 8) {
    Slot *sl = pop_tmpstack(1);
    pos = sl->st_ofs;
    capture_begin();
    Printftn("ldr x16, [x20, #%d]", ofs);
    Printftn("str x16, %s", mem_op(buf, sl->st_ofs, lvar_ptr, 8, "x17"));
    insert_captured(sl->loc);
  }
  return pos;
}

void push_by_ty(Type *ty) {
  switch (ty->kind) {
  case TY_VOID:    return;
  case TY_LDOUBLE:
  case TY_DOUBLE:
  case TY_FLOAT:   gen_pushf(); return;
  case TY_BITINT:  push_bitint(ty->size); return;
  default:         gen_push(); return;
  }
}

void pop_by_ty(Type *ty) {
  switch (ty->kind) {
  case TY_VOID:    return;
  case TY_LDOUBLE:
  case TY_DOUBLE:
  case TY_FLOAT:   gen_popf(0); return;
  case TY_BITINT: {
    int pos = pop_bitint(ty->size);
    add_imm("x2", lvar_ptr, pos);
    gen_mem_copy("x2", "x20", ty->size);
    return;
  }
  default: gen_pop("x0"); return;
  }
}
