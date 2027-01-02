// 中間表現: 命令ごとの出力のうち、呼び出し・戻り値・まとめて書く命令・アトミック・インラインアセンブリ（AArch64）

#include "../ir_int.h"

// 呼び出し in の引数を xr に置くか
static bool ir_is_arg_reg(IrInst *in, int r) {
  for (int i = 0; i < in->nargs; i++) {
    Type *aty = in->argtys ? in->argtys[i] : NULL;
    if (in->argregs[i] < 0 || in->args[i]->fp)
      continue;
    int n = 1;
    if (aty) {
      ArgInfo ai = gen_classify(aty);
      if (ai.cls == AC_HFA)
        continue;
      n = ai.nreg;
    }
    if (r >= in->argregs[i] && r < in->argregs[i] + n)
      return true;
  }
  return false;
}

// 関数の呼び出し
void ir_emit_call(IrInst *in) {
  // スタックで渡す引数（2026-11-21）: sp を下げて [sp + オフセット] に書く。作業用は x16・x17・x8 だけ
  // （値に割り当てる x9〜x15・x19〜x28 を壊さない。x8 の大きな戻り値の領域はこの後で入れる）
  if (in->stkargs) {
    ir_add_imm(aSP(), aSP(), -in->stkargs);
    ir_sp_adj = in->stkargs;     // 戻ったら 0（ir_fmem）
    for (int i = 0; i < in->nargs; i++) {
      if (in->argregs[i] >= 0)
        continue;
      int64_t off = -1 - (int64_t)in->argregs[i];
      IrInst *a = in->args[i];
      Type *aty = in->argtys ? in->argtys[i] : NULL;
      if (aty) {
        // 構造体（16 バイトまで・HFA）: アドレスから中身をそのまま写す
        AOp base = ir_base_srcA(a, aX(16));
        if (!ao_same(base, aX(16)))
          E2("mov", aX(16), base);
        for (int k = 0; k < aty->size; k += 8) {
          load_gp_exact("x8", "x16", k, MIN(8, aty->size - k));
          store_gp_exact("x8", "sp", off + k, MIN(8, aty->size - k));
        }
      } else if (a->fp) {
        E2("str", ir_fsrcA(a, 30), ir_memop(off, aSP(), a->fsz, aX(17)));
      } else if (ir_arg_const(in, i)) {
        ir_mov_imm(aX(16), a->imm);
        E2("str", aX(16), ir_memop(off, aSP(), 8, aX(17)));
      } else {
        E2("str", ir_srcA(a, aX(16)), ir_memop(off, aSP(), 8, aX(17)));
      }
    }
  }
  // 関数のポインタが、引数を置く x0〜x7 にあれば、引数を写す前に x17 へ
  bool fn_x17 = false;
  if (!in->sym && in->a->reg && ir_is_low_reg(in->a->reg) && ir_is_arg_reg(in, ir_phys(in->a->reg))) {
    E2("mov", aX(17), aX(ir_phys(in->a->reg)));
    fn_x17 = true;
  }
  int pdst[16], fdst[16];
  IrInst *psrc[16], *fsrc[16];
  bool pimm[16], fimm[16] = {0};
  int np = 0, nf = 0;
  for (int i = 0; i < in->nargs; i++) {
    IrInst *a = in->args[i];
    Type *aty = in->argtys ? in->argtys[i] : NULL;
    if (in->argregs[i] < 0)
      continue;
    if (!aty && !a->fp) {
      // 整数の引数は、最後にまとめて並列に写す（値が x0〜x7 にもあるため）
      pdst[np] = in->argregs[i];
      psrc[np] = a;
      pimm[np++] = ir_arg_const(in, i);
      continue;
    }
    if (aty) {
      // 構造体: アドレスから読み込む（HFA は v、それ以外は x。x16 と x17 だけを使う）
      ArgInfo ai = gen_classify(aty);
      AOp base = ir_base_srcA(a, aX(16));
      if (ai.cls == AC_HFA) {
        for (int k = 0; k < ai.nreg; k++)
          E2("ldr", aF(in->argregs[i] + k, ai.elem_sz), aMem(base, k * ai.elem_sz));
      } else {
        if (!ao_same(base, aX(16)))
          E2("mov", aX(16), base);
        for (int k = 0; k < ai.nreg; k++)
          load_gp_exact(xreg[in->argregs[i] + k], "x16", k * 8, MIN(8, aty->size - k * 8));
      }
      continue;
    }
    fdst[nf] = in->argregs[i];      // 浮動小数点も同じ（v0〜v7）
    fsrc[nf++] = a;
  }
  ir_par_move(np, pdst, psrc, pimm, false);
  ir_par_move(nf, fdst, fsrc, fimm, true);
  if (in->ty && is_mem_rtn(in->ty))
    ir_add_imm(aX(8), aX(29), ir_fofs(in->rtn_slot)); // 大きな構造体の戻り値の領域
  if (in->sym) {
    ir_call_sym(in->sym);
  } else {
    AOp f = fn_x17 ? aX(17) : ir_base_srcA(in->a, aX(17));
    E1("blr", f);
  }
  if (in->stkargs) {
    ir_add_imm(aSP(), aSP(), in->stkargs);
    ir_sp_adj = 0;
  }
  if (in->ty && !is_mem_rtn(in->ty)) {
    // レジスタで返された構造体を、戻り値の領域に書く
    ArgInfo ai = gen_classify(in->ty);
    ir_add_imm(aX(16), aX(29), ir_fofs(in->rtn_slot));
    if (ai.cls == AC_HFA) {
      for (int k = 0; k < ai.nreg; k++)
        E2("str", aF(k, ai.elem_sz), aMem(aX(16), k * ai.elem_sz));
    } else {
      for (int k = 0; k < ai.nreg; k++)
        store_gp_exact(xreg[k], "x16", k * 8, MIN(8, in->ty->size - k * 8));
    }
    return;
  }
  if (!in->size || (!in->reg && !in->spill) || ir_fused[in->id])
    return;
  if (in->fp) {
    if (!ao_same(ir_fdstA(in), aF(0, in->fsz)))
      E2("fmov", ir_fdstA(in), aF(0, in->fsz));
    ir_finish_fdstA(in);
    return;
  }
  // AAPCS64 では 8 バイトより小さい戻り値の上位ビットは不定
  if (in->size < 8 && !(in->size == 4 && in->low32))
    ir_emit_extA(ir_dstA(in), aX(0), in->size, in->sign);
  else if (!ao_same(ir_dstA(in), aX(0)))
    E2("mov", ir_dstA(in), aX(0));
  ir_finish_dstA(in);
}

// __builtin_alloca
void ir_emit_alloca(IrInst *in) {
  // parse_builtin.c の builtin_alloca と同じ（2026-11-21）。sp を下げ、ガードページを飛び越えないよう上から 4KB
  // ごとに触る。使うのは x16・x17 だけ。sp は関数の出口で x29 から戻る
  AOp n = ir_srcA(in->a, aX(16));
  int64_t c = count();
  E2("mov", aX(17), aSP());
  E3("sub", aX(16), aX(17), n);
  Printstn("and x16, x16, #-16");
  E2("mov", aSP(), aX(16));
  Printfsn(".L.alloca.%" PRIi64 ":", c);
  Printstn("sub x17, x17, #4096");
  Printstn("cmp x17, x16");
  Printftn("b.lo .L.alloca_end.%" PRIi64, c);
  Printstn("ldr xzr, [x17]");
  Printftn("b .L.alloca.%" PRIi64, c);
  Printfsn(".L.alloca_end.%" PRIi64 ":", c);
  E2("mov", ir_dstA(in), aX(16));
  ir_finish_dstA(in);
}

void ir_emit_memzero(IrInst *in) {
  AOp dst = ir_base_srcA(in->a, aX(16));
  if (in->imm > 256) {
    gen_mem_zero(ao_name(dst), in->imm); // 使うのは土台と x17 だけ（大きいものは文字列の行のまま）
    return;
  }
  // gen_copy.c の gen_mem_zero と同じ命令を、型付きの記録で（2026-11-16）
  for (int64_t i = 0; i < in->imm;) {
    int64_t rem = in->imm - i;
    int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    E2(st_ins(p2), aR(p2 == 8 ? 'x' : 'w', 31), aMem0(dst, i));
    i += p2;
  }
}

void ir_emit_cas(IrInst *in) {
  // gen_atomic.c の gen_cas と同じ。x3 = アドレス、x2 = 期待する値のアドレス、x0 = 新しい値、x1 = 期待する値、
  // x4 = 今の値、w5 = stlxr の結果（x0〜x7 は割り当てないので、作業用に使える）
  int sz = in->size;
  E2("mov", aX(3), ir_srcA(in->a, aX(16)));
  E2("mov", aX(2), ir_srcA(in->b, aX(16)));
  E2("mov", aX(0), ir_srcA(in->c, aX(16)));
  const char *nv = gp_of("x0", sz), *ex = gp_of("x1", sz), *cur = gp_of("x4", sz);
  int64_t c = count();
  const char *d = ao_name(ir_dstA(in));
  Printftn("%s %s, [x2]", ld_ins(sz, true), ex);
  Printfsn(".L.cas.%" PRIi64 ":", c);
  Printftn("%s %s, [x3]", ldaxr_ins(sz), cur);
  Printftn("cmp %s, %s", cur, ex);
  Printftn("b.ne .L.cas_fail.%" PRIi64, c);
  Printftn("%s w5, %s, [x3]", stlxr_ins(sz), nv);
  Printftn("cbnz w5, .L.cas.%" PRIi64, c);
  Printftn("mov %s, #1", d);
  Printftn("b .L.cas_end.%" PRIi64, c);
  Printfsn(".L.cas_fail.%" PRIi64 ":", c);
  Printstn("clrex");
  Printftn("%s %s, [x2]", st_ins(sz), cur);
  Printftn("mov %s, #0", d);
  Printfsn(".L.cas_end.%" PRIi64 ":", c);
  ir_finish_dstA(in);
}

void ir_emit_xchg(IrInst *in) {
  // gen_atomic.c の gen_exch と同じ。x3 = アドレス、x0 = 書く値、x4 = 前の値、w5 = stlxr の結果
  int sz = in->size;
  E2("mov", aX(3), ir_srcA(in->a, aX(16)));
  E2("mov", aX(0), ir_srcA(in->b, aX(16)));
  int64_t c = count();
  Printfsn(".L.xchg.%" PRIi64 ":", c);
  Printftn("%s %s, [x3]", ldaxr_ins(sz), gp_of("x4", sz));
  Printftn("%s w5, %s, [x3]", stlxr_ins(sz), gp_of("x0", sz));
  Printftn("cbnz w5, .L.xchg.%" PRIi64, c);
  if (!in->reg && !in->spill)
    return;
  if (sz == 8)
    E2("mov", ir_dstA(in), aX(4));
  else
    ir_emit_extA(ir_dstA(in), aX(4), sz, in->sign);
  ir_finish_dstA(in);
}

void ir_emit_memcpy(IrInst *in) {
  // gen_mem_copy は x16・x17 を使うので、逃がした値は x6・x7 に読み込む（x0〜x7 は割り当てない。
  // コピーそのものは文字列の行のまま）
  AOp dst = ir_base_srcA(in->a, aX(7));
  AOp src = ir_base_srcA(in->b, aX(6));
  if (in->imm > 256) {
    gen_mem_copy(ao_name(src), ao_name(dst), in->imm);
    return;
  }
  // gen_copy.c の gen_mem_copy と同じ命令を、型付きの記録で（2026-11-16）
  for (int64_t i = 0; i < in->imm;) {
    int64_t rem = in->imm - i;
    if (rem >= 16) {    // A53 では stp は str 1 つと同じ速さ（2026-12-23）
      E3("ldp", aX(16), aX(17), aMem0(src, i));
      E3("stp", aX(16), aX(17), aMem0(dst, i));
      i += 16;
      continue;
    }
    int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    AOp r = aR(p2 == 8 ? 'x' : 'w', 16);
    E2(ld_ins(p2, true), r, aMem0(src, i));
    E2(st_ins(p2), r, aMem0(dst, i));
    i += p2;
  }
}

// インラインアセンブリ
void ir_emit_asm(IrInst *in) {
  Node *node = in->asm_node;
  for (int i = 0; i < in->nargs; i++) {
    IrInst *a = in->args[i];
    int r = in->argregs[i];
    if (r >= ASM_FP_BASE) {
      AOp v = ir_fsrcA(a, 30);
      E2("fmov", aF(r - ASM_FP_BASE, a->fsz), v);
    } else {
      AOp v = ir_srcA(a, aX(16));
      E2("mov", aX(r), v);
    }
  }
  if (is_plain_asm(node)) {
    Printftn("%s", node->gasm.str_tok->str);
    return;
  }
  asm_ops_cnt = 0;
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next)
    asm_ops[asm_ops_cnt++] = ap;
  for (AsmParam *ap = node->gasm.inputs; ap; ap = ap->next)
    asm_ops[asm_ops_cnt++] = ap;
  asm_labels_start = asm_ops_cnt;
  asm_goto_tramp = 0;
  asm_body(node, count());
}

void ir_emit_asmout(IrInst *in) {
  int r = (int)in->imm;
  if (!in->reg && !in->spill)
    return;
  if (in->fp) {
    E2("fmov", ir_fdstA(in), aF(r - ASM_FP_BASE, in->fsz));
    ir_finish_fdstA(in);
  } else {
    E2("mov", ir_dstA(in), aX(r));
    ir_finish_dstA(in);
  }
}

// レジスタで渡された構造体の引数を、場所に書く
void ir_emit_param_struct(IrInst *in) {
  ArgInfo ai = gen_classify(in->ty);
  ir_add_imm(aX(16), aX(29), ir_fofs(in->rtn_slot));
  if (ai.cls == AC_HFA) {
    for (int i = 0; i < ai.nreg; i++)
      E2("str", aF((int)in->imm + i, ai.elem_sz), aMem(aX(16), i * ai.elem_sz));
  } else {
    for (int i = 0; i < ai.nreg; i++)
      store_gp_exact(xreg[in->imm + i], "x16", i * 8, MIN(8, in->ty->size - i * 8));
  }
}

// 戻り値を x0・v0 などに置いて、出口へ飛ぶ
void ir_emit_ret(IrInst *in) {
  if (in->nargs) {
    // 部品に分けた構造体（x0・x1、HFA は v0〜v3。値が x0〜x7・v0〜v7 にもあるので、並列に写す）
    int pdst[8];
    bool pimm[8] = {0};
    for (int k = 0; k < in->nargs; k++)
      pdst[k] = k;
    ir_par_move(in->nargs, pdst, in->args, pimm, in->args[0]->fp);
  } else if (in->a && in->ty) {
    // 構造体: アドレスから x0・x1（HFA なら v0〜v3）に読み込む（x16・x17 だけを使う）
    ArgInfo ai = gen_classify(in->ty);
    AOp base = ir_base_srcA(in->a, aX(16));
    if (!ao_same(base, aX(16)))
      E2("mov", aX(16), base);
    if (ai.cls == AC_HFA) {
      for (int k = 0; k < ai.nreg; k++)
        E2("ldr", aF(k, ai.elem_sz), aMem(aX(16), k * ai.elem_sz));
    } else {
      for (int k = 0; k < ai.nreg; k++)
        load_gp_exact(xreg[k], "x16", k * 8, MIN(8, in->ty->size - k * 8));
    }
  } else if (in->a && in->a->fp) {
    AOp v = ir_fsrcA(in->a, 30);
    if (!ao_same(v, aF(0, in->a->fsz)))
      E2("fmov", aF(0, in->a->fsz), v);
  } else if (in->a) {
    AOp v = ir_srcA(in->a, aX(16));
    if (!ao_same(v, aX(0)))
      E2("mov", aX(0), v);
  }
  // 出口ですることがなければ（か、ldp 1 つだけなら）、終わりまで飛ばずにその場で戻る（2026-12-29。いちばん後ろのブロックは、
  // そのまま出口に落ちる）
  if (ir_ret_here && in->bb != ir_order[ir_nmain - 1]) {
    if (ir_small_frame)
      E3("ldp", aX(29), aX(30), aMemPost(aSP(), ir_small_frame));
    E0("ret");
    return;
  }
  {
    char lb[STRBUF_SZ];
    snprintf(lb, STRBUF_SZ, ".L.ir.%" PRIi64 ".rtn", ir_label_base);
    E1("b", aText(lb));
  }
}
