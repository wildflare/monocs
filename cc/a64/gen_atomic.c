// コード生成: 原子的な操作（LSE 命令は使わず、排他ロード・ストアのループで行う）

#include "../gen_int.h"

//
// 原子的な操作（LSE 命令は使わず、排他ロード・ストアのループで行う）
//
const char *ldaxr_ins(int sz) {
  switch (sz) {
  case 1: return "ldaxrb";
  case 2: return "ldaxrh";
  case 4:
  case 8: return "ldaxr";
  }
  internal_error();
}

const char *stlxr_ins(int sz) {
  switch (sz) {
  case 1: return "stlxrb";
  case 2: return "stlxrh";
  case 4:
  case 8: return "stlxr";
  }
  internal_error();
}

void gen_cas(Node *node) {
  gen_expr(node->cas.addr);
  gen_push();
  gen_expr(node->cas.old_val);
  gen_push();
  gen_expr(node->cas.new_val);

  const char *old = pop_inreg("x2");
  const char *addr = pop_inreg("x3");

  Type *ty = node->cas.addr->ty->base;
  if (!(is_gp_ty(ty) || ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE))
    error_tok(node->tok, "unsupported type for atomic CAS");

  int sz = ty->size;
  if (ty->kind == TY_FLOAT)
    Printstn("fmov w0, s0");
  else if (ty->kind == TY_DOUBLE)
    Printstn("fmov x0, d0");

  const char *nv = gp_of("x0", sz);
  const char *ex = gp_of("x1", sz);
  const char *cur = gp_of("x16", sz);
  int64_t c = count();

  Printftn("%s %s, [%s]", ld_ins(sz, true), ex, old);
  Printfsn(".L.cas.%" PRIi64 ":", c);
  Printftn("%s %s, [%s]", ldaxr_ins(sz), cur, addr);
  Printftn("cmp %s, %s", cur, ex);
  Printftn("b.ne .L.cas_fail.%" PRIi64, c);
  Printftn("%s w17, %s, [%s]", stlxr_ins(sz), nv, addr);
  Printftn("cbnz w17, .L.cas.%" PRIi64, c);
  Printstn("mov w0, #1");
  Printftn("b .L.cas_end.%" PRIi64, c);
  Printfsn(".L.cas_fail.%" PRIi64 ":", c);
  Printstn("clrex");
  Printftn("%s %s, [%s]", st_ins(sz), cur, old);
  Printstn("mov w0, #0");
  Printfsn(".L.cas_end.%" PRIi64 ":", c);
}

void gen_exch(Node *node, bool is_void) {
  gen_expr(node->m.lhs);
  gen_push();
  gen_expr(node->m.rhs);
  const char *reg = pop_inreg("x1");

  Type *ty = node->ty;
  if (!(is_gp_ty(ty) || ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE))
    error_tok(node->tok, "unsupported type for atomic exchange");

  int sz = ty->size;
  if (ty->kind == TY_FLOAT)
    Printstn("fmov w0, s0");
  else if (ty->kind == TY_DOUBLE)
    Printstn("fmov x0, d0");

  int64_t c = count();
  Printfsn(".L.xchg.%" PRIi64 ":", c);
  Printftn("%s %s, [%s]", ldaxr_ins(sz), gp_of("x16", sz), reg);
  Printftn("%s w17, %s, [%s]", stlxr_ins(sz), gp_of("x0", sz), reg);
  Printftn("cbnz w17, .L.xchg.%" PRIi64, c);

  if (is_void)
    return;
  switch (ty->kind) {
  case TY_FLOAT:  Printstn("fmov s0, w16"); return;
  case TY_DOUBLE: Printstn("fmov d0, x16"); return;
  }
  Printstn("mov x0, x16");
  if (!ty->is_unsigned && sz < 4)
    Printftn("%s w0, w0", sz == 1 ? "sxtb" : "sxth");
}
