// 中間表現: インラインアセンブリ

#include "ir_int.h"

// インラインアセンブリ: オペランドに x0〜x7・v0〜v7 を順に割り当てる（値の割り当てには使わないレジスタ）。
// 壊すと書かれたレジスタ（clobber）はオペランドに使わない（GCC と同じ。2026-12-13 まで使っていて、mbedTLS の
// bn_mul.h の掛け算で入力が x4 に置かれ、本文の ldr x4 で上書きされた）。
// 本文が壊してよいのは、それらと x16・x17 だけ（ほかを壊すものは、今までのコード生成に任せる）
void ir_asm(Node *node) {
  if (node->gasm.labels)
    ir_unsupported();
  bool clob[64] = {0};
  if (node->gasm.clobbers) {
    Token *start = node->gasm.clobbers;
    for (Token *t = start; t->kind != TK_COLON && t->kind != TK_COLON2 && t->kind != TK_RPAREN;
         t = t->next) {
      if (t != start)
        t = skip_tk(t, TK_COMMA);
      if (equal(t, "\"cc\"") || equal(t, "\"memory\""))
        continue;
      int r = asm_reg_no(t->str, NULL);
      if (r < 0)
        continue;
      if (!(r <= 7 || r == 16 || r == 17 || (r >= ASM_FP_BASE && r <= ASM_FP_BASE + 7)))
        ir_unsupported();
      clob[r] = true;
    }
  }
  IrInst *in = ir_new(IR_ASM);
  in->asm_node = node;
  in->argregs = ir_alloc(sizeof(int) * 32);
  int ngp = 0, nfp = 0;
  for (int k = 0; k < 2; k++) {
    for (AsmParam *ap = k ? node->gasm.inputs : node->gasm.outputs; ap; ap = ap->next) {
      if (ap->kind == ASMOP_NUM && k == 1)
        continue;
      if (ap->kind == ASMOP_REG && ap->arg->kind == ND_VAR && ap->arg->m.var->asm_name)
        ir_unsupported(); // レジスタ変数
      if (k == 1 && ap->match) {
        ap->reg = ap->match->reg;
      } else if (ap->kind == ASMOP_REG && ap->is_fp_reg) {
        while (nfp < 8 && clob[ASM_FP_BASE + nfp])
          nfp++;
        if (nfp == 8)
          ir_unsupported();
        ap->reg = ASM_FP_BASE + nfp++;
      } else if (ap->kind == ASMOP_REG || ap->kind == ASMOP_MEM) {
        while (ngp < 8 && clob[ngp])
          ngp++;
        if (ngp == 8)
          ir_unsupported();
        ap->reg = ngp++;
      } else {
        ir_unsupported();
      }
      IrInst *v;
      if (ap->kind == ASMOP_MEM) {
        v = ir_addr(ap->arg); // 出力でも、場所のアドレスを渡す
      } else if (k == 0) {
        if (!ir_value_ty(ap->arg->ty) || ir_is_bitfield(ap->arg))
          ir_unsupported();
        if (!ap->is_inout)
          continue; // 出力だけ: 本文の後で受け取る
        IrInst *addr;
        v = ir_read_lvalue(ap->arg, &addr);
      } else {
        Type *ty = ap->var ? ap->var->ty : ap->arg->ty;
        if (!ir_value_ty(ty) || (ap->is_fp_reg && !ir_fp_ty(ty)) || (!ap->is_fp_reg && ir_fp_ty(ty)))
          ir_unsupported();
        v = ir_cast(ir_expr(ap->arg), ap->arg->ty, ty);
      }
      in->argregs[in->nargs] = ap->reg;
      ir_add_arg(in, v);
    }
  }
  ir_emit(in);
  // 出力を、x0〜x7 を壊しうる命令（TLS のアドレスなど）より前に、すべて受け取る
  IrInst *outs[16];
  int nout = 0;
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next) {
    if (ap->kind != ASMOP_REG)
      continue;
    IrInst *o = ir_new(IR_ASMOUT);
    o->imm = ap->reg;
    ir_set_class(o, ap->arg->ty);
    if (o->fp != (ap->reg >= ASM_FP_BASE))
      ir_unsupported();
    outs[nout++] = ir_emit(o);
  }
  nout = 0;
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next) {
    if (ap->kind != ASMOP_REG)
      continue;
    IrInst *v = ir_normalize(outs[nout++], ap->arg->ty);
    IrInst *addr = ir_is_ssa_node(ap->arg) ? NULL : ir_addr(ap->arg);
    ir_write_lvalue(ap->arg, addr, v);
  }
}
