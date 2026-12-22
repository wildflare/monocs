// 中間表現: 命令ごとの出力（AArch64）

#include "ir_int.h"

// ロード・ストアの番地。土台は x16、アドレス計算の作業用は x8
static AOp ir_mem_operand(IrInst *in) {
  AOp base = in->fp_base ? aX(29) : ir_base_srcA(in->a, aX(16));
  if (in->c)
    return aMemIdx(base, ir_srcA(in->c, aX(8)), in->shift);
  if (in->fp_base)
    return ir_fmem(in->imm, in->size, aX(8));
  return ir_memop(in->imm, base, in->size, aX(8));
}

// codegen の gen_load と同じ ldar（seq_cst の読み出し）。ldar はアドレッシングモードを持たない
static void ir_emit_load_acquire(IrInst *in) {
  static const char *const ldar[] = {[1] = "ldarb", [2] = "ldarh", [4] = "ldar", [8] = "ldar"};
  AOp base = ir_base_srcA(in->a, aX(16));
  AOp d = ir_dstA(in);
  E2(ldar[in->size], in->size == 8 ? d : aWof(d), aMem(base, 0));
  if (in->sign && in->size < 8)
    ir_emit_extA(d, d, in->size, true);
  ir_finish_dstA(in);
}

static void ir_emit_load(IrInst *in) {
  if (in->acq) {
    ir_emit_load_acquire(in);
    return;
  }
  AOp mem = ir_mem_operand(in);
  if (in->fp) {
    E2("ldr", ir_fdstA(in), mem);
    ir_finish_fdstA(in);
    return;
  }
  AOp d = ir_dstA(in);
  switch (in->size) {
  case 1: in->sign ? E2("ldrsb", d, mem) : E2("ldrb", aWof(d), mem); break;
  case 2: in->sign ? E2("ldrsh", d, mem) : E2("ldrh", aWof(d), mem); break;
  case 4: in->sign && !in->low32 ? E2("ldrsw", d, mem) : E2("ldr", aWof(d), mem); break;
  default: E2("ldr", d, mem); break;
  }
  ir_finish_dstA(in);
}

static void ir_emit_store(IrInst *in) {
  // 値は x17
  AOp v = in->b->fp ? ir_fsrcA(in->b, 31) : ir_srcA(in->b, aX(17));
  AOp mem = ir_mem_operand(in);
  if (in->b->fp) {
    E2("str", v, mem);
    return;
  }
  switch (in->size) {
  case 1: E2("strb", aWof(v), mem); break;
  case 2: E2("strh", aWof(v), mem); break;
  case 4: E2("str", aWof(v), mem); break;
  default: E2("str", v, mem); break;
  }
}

// 引数
static void ir_emit_param(IrInst *in) {
  // 入口のブロックで、関数の呼び出しより前にあるので、x0〜x7 はまだ引数のまま
  if (!in->reg && !in->spill)
    return;
  if (in->fp) {
    AOp r = aF((int)in->imm, in->fsz);
    if (in->reg)
      E2("fmov", ir_fdstA(in), r);
    else
      E2("str", r, ir_fmem(in->spill, in->fsz, aX(16)));
    return;
  }
  if (in->reg) {
    if (ir_phys(in->reg) != in->imm)
      E2("mov", aX(ir_phys(in->reg)), aX((int)in->imm));
  } else
    E2("str", aX((int)in->imm), ir_fmem(in->spill, 8, aX(16)));
}

// 定数
static void ir_emit_const(IrInst *in) {
  if (!in->reg && !in->spill)
    return; // 即値として埋め込んだ
  if (in->fp) {
    uint64_t bits = in->op == IR_FCONST ? (uint64_t)in->imm : 0;
    if (!bits) {
      E2("fmov", ir_fdstA(in), aR(in->fsz == 4 ? 'w' : 'x', 31));
    } else {
      AOp t = aR(in->fsz == 4 ? 'w' : 'x', 16);
      ir_mov_imm(t, in->fsz == 4 ? (int64_t)(uint32_t)bits : (int64_t)bits);
      E2("fmov", ir_fdstA(in), t);
    }
    ir_finish_fdstA(in);
    return;
  }
  ir_mov_imm(ir_dstA(in), in->op == IR_CONST ? in->imm : 0);
  ir_finish_dstA(in);
}

// 写し（SSA を抜けるときに入れたもの）
static void ir_emit_copy(IrInst *in) {
  IrInst *dst = in->b ? in->b : in;
  if (!dst->reg && !dst->spill)
    return; // 使われない
  if (dst->fp) {
    AOp s = ir_fsrcA(in->a, 31);
    if (dst->reg) {
      AOp d = aF(dst->reg - 32, dst->fsz);
      if (!ao_same(d, s))
        E2("fmov", d, s);
    } else {
      E2("str", s, ir_fmem(dst->spill, dst->fsz, aX(16)));
    }
    return;
  }
  AOp s = ir_srcA(in->a, aX(17));
  if (dst->reg) {
    if (!ao_same(aX(ir_phys(dst->reg)), s))
      E2("mov", aX(ir_phys(dst->reg)), s);
  } else {
    E2("str", s, ir_fmem(dst->spill, 8, aX(16)));
  }
}

// 平方根
static void ir_emit_fsqrt(IrInst *in) {
  if (in->sqrt_nonneg) {  // 引数が負にならない: errno を設定することはない
    AOp d = ir_fdstA(in);
    E2("fsqrt", d, ir_fsrcA(in->a, 30));
    ir_finish_fdstA(in);
    return;
  }
  // 負の数（結果が NaN）のときだけ、errno のために sqrt を呼ぶ（GCC と同じ）。
  // 結果は v30 に作る（結果のレジスタが引数と同じでも、遅い経路で引数を渡せるように）
  AOp a = ir_fsrcA(in->a, 31);
  AOp t = aF(30, in->fsz);
  int64_t c = count();
  char lb[STRBUF_SZ];
  snprintf(lb, STRBUF_SZ, ".L.ir.sqrt.%" PRIi64, c);
  E2("fsqrt", t, a);
  E2("fcmp", t, t);
  E1("b.vc", aText(lb));
  E2("fmov", aF(0, in->fsz), a);
  ir_call_sym(in->sym);
  E2("fmov", t, aF(0, in->fsz));
  Printfsn("%s:", lb);
  if (in->reg)
    E2("fmov", ir_fdstA(in), t);
  ir_finish_fdstA(in);
}

// 浮動小数点の比較
static void ir_emit_fcmp(IrInst *in) {
  AOp a = ir_fsrcA(in->a, 30);
  if (ir_imm_operand(in, in->b) && !in->b->reg && !in->b->spill) {
    E2("fcmp", a, aFZero());
  } else {
    AOp b = ir_fsrcA(in->b, 31);
    E2("fcmp", a, b);
  }
  if (ir_fused[in->id])
    return;
  E2("cset", ir_dstA(in), aCond(in->cond));
  ir_finish_dstA(in);
}

// 整数の二項演算（余りを除く）
static void ir_emit_binary(IrInst *in) {
  static const char *const names[] = {
    [IR_ADD] = "add", [IR_SUB] = "sub", [IR_MUL] = "mul", [IR_SDIV] = "sdiv",
    [IR_UDIV] = "udiv", [IR_AND] = "and", [IR_OR] = "orr", [IR_XOR] = "eor",
    [IR_SHL] = "lsl", [IR_SHR] = "lsr", [IR_SAR] = "asr",
  };
  if (ir_fused[in->id])
    return;   // x & 2^k を分岐（tbz・tbnz）とまとめた（IR_CBR が出す）
  // add・sub の即値の形では、番号 31 は xzr ではなく sp（定数 0 の入力は mov で x16 に。2026-11-21、QuickJS）
  bool imm_b = ir_imm_operand(in, in->b);  // 定数がレジスタを持っていても即値で（2026-11-21）
  AOp a = imm_b && (in->op == IR_ADD || in->op == IR_SUB) ? ir_base_srcA(in->a, aX(16)) : ir_srcA(in->a, aX(16));
  AOp d = ir_dstA(in);
  bool w = in->wform || ir_nsw_w(in) || (in->op == IR_SAR && in->low32 && ir_sar_w_ok(in));
  if (w) {
    a = aWof(a);
    d = aWof(d);
  }
  if ((in->op == IR_SHR || in->op == IR_SAR) && in->bshift) {
    // (a << l) >> r（ir_fold_bfx。x の形）
    int l = in->bshift & 63, r = (int)in->b->imm;
    bool u = in->op == IR_SHR;
    if (r >= l)
      E4(u ? "ubfx" : "sbfx", d, a, aI(r - l), aI(64 - r));
    else
      E4(u ? "ubfiz" : "sbfiz", d, a, aI(l - r), aI(64 - l));
  } else if (imm_b && in->op == IR_MUL) {
    int k, m;
    if (ir_mul_shape(in->b->imm, &k, &m, NULL) > 0) {
      E4("add", d, a, a, aShift("lsl", k));             // a × (2^k + 1)
    } else {
      AOp t = w ? aR('w', 17) : aX(17);
      E3("lsl", t, a, aI(k));
      E3("sub", d, t, a);                               // a × (2^k - 1)
    }
    if (m)
      E3("lsl", d, d, aI(m));
  } else if (imm_b && in->b->imm < 0 && (in->op == IR_ADD || in->op == IR_SUB)) {
    E3(in->op == IR_ADD ? "sub" : "add", d, a, aI(-in->b->imm));
  } else if (imm_b) {
    bool logic = in->op == IR_AND || in->op == IR_OR || in->op == IR_XOR;
    E3(names[in->op], d, a, aI(logic && w ? (int64_t)(uint32_t)in->b->imm : in->b->imm));
  } else if (in->bshift) {
    static const char *const sh[] = {"", "lsl", "lsr", "asr"};
    if (w && (in->bshift & 63) >= 32)
      internal_error();   // ir_fold_shifted は w の形には 32 未満だけ
    AOp b = ir_srcA(in->b, aX(17));
    E4(names[in->op], d, a, w ? aWof(b) : b, aShift(sh[in->bshift >> 6], in->bshift & 63));
  } else {
    AOp b = ir_srcA(in->b, aX(17));
    E3(names[in->op], d, a, w ? aWof(b) : b);
  }
  if (w && in->nsw && !in->low32)
    E2("sxtw", ir_dstA(in), d);
  ir_finish_dstA(in);
}

// 余り（割って、掛けて、引く）
static void ir_emit_rem(IrInst *in) {
  AOp a = ir_srcA(in->a, aX(16));
  AOp b = ir_srcA(in->b, aX(17));
  if (ir_nsw_w(in)) {
    AOp d = ir_dstA(in);
    E3("sdiv", aR('w', 8), aWof(a), aWof(b));
    E4("msub", aWof(d), aR('w', 8), aWof(b), aWof(a));
    if (!in->low32)
      E2("sxtw", d, aWof(d));
  } else {
    E3(in->op == IR_SREM ? "sdiv" : "udiv", aX(8), a, b);
    E4("msub", ir_dstA(in), aX(8), b, a);
  }
  ir_finish_dstA(in);
}

static void ir_emit_bswap(IrInst *in) {
  AOp d = ir_dstA(in), a = ir_srcA(in->a, aX(16));
  if (in->size == 8)
    E2("rev", d, a);
  else
    E2(in->size == 4 ? "rev" : "rev16", aWof(d), aWof(a));   // 上位は 0（size 2 の入力は上位が 0）
  ir_finish_dstA(in);
}

// size バイトへの拡張
static void ir_emit_ext(IrInst *in) {
  if (in->low32 && in->size == 4) {
    // 下位 32 ビットだけが使われるので、拡張しない
    AOp d = ir_dstA(in), a = ir_srcA(in->a, aX(16));
    if (!ao_same(d, a))
      E2("mov", d, a);
    ir_finish_dstA(in);
    return;
  }
  {
    AOp d = ir_dstA(in);
    ir_emit_extA(d, ir_srcA(in->a, aX(16)), in->size, in->sign);
  }
  ir_finish_dstA(in);
}

// 整数の比較（ccmp も）
static void ir_emit_cmp(IrInst *in) {
  bool imm_b = ir_imm_operand(in, in->b);  // 定数がレジスタを持っていても即値で（2026-11-21）
  AOp a = imm_b ? ir_base_srcA(in->a, aX(16)) : ir_srcA(in->a, aX(16));    // 即値の形では 31 は sp
  bool w = ir_cmp_w(in);
  if (in->c) {
    // ccmp a, b|#imm5, #nzcv, ccond: ccond が成り立たなければ、cond が偽になるフラグ（ir_ccmp_chain）
    static const int8_t nzcv_false[] = {
      [CC_EQ] = 0, [CC_NE] = 4, [CC_LT] = 0, [CC_LE] = 0, [CC_GT] = 4,
      [CC_GE] = 8, [CC_LO] = 2, [CC_LS] = 2, [CC_HI] = 0, [CC_HS] = 0,
    };
    if (in->cond > CC_HS || in->ccond > CC_HS)
      internal_error();
    AOp b = imm_b && in->b->imm >= 0 && in->b->imm < 32 ? aI(in->b->imm) : ir_srcA(in->b, aX(17));
    if (w) {
      a = aWof(a);
      if (b.kind == AO_REG)
        b = aWof(b);
    }
    E4("ccmp", a, b, aI(nzcv_false[in->cond]), aCond(in->ccond));
  } else if (imm_b) {
    if (in->b->imm < 0)
      E2("cmn", w ? aWof(a) : a, aI(-in->b->imm));
    else
      E2("cmp", w ? aWof(a) : a, aI(in->b->imm));
  } else {
    AOp b = ir_srcA(in->b, aX(17));
    E2("cmp", w ? aWof(a) : a, w ? aWof(b) : b);
  }
  if (ir_fused[in->id])
    return; // 次の条件分岐が b.cond にする
  E2("cset", ir_dstA(in), aCond(in->cond));
  ir_finish_dstA(in);
}

static void ir_emit_select(IrInst *in) {
  // a が 0 でなければ b、0 なら c（2026-11-26）。a が直前の比較ならその条件のまま（ir_mark_fused）、
  // ほかは a を 0 と比べる（IR_CBR の cbnz と同じく、32 ビットに収まる値は w で）
  int cond = CC_NE;
  if (ir_fused[in->a->id]) {
    cond = in->a->cond;
  } else if (ir_fits(in->a, 32, true) || ir_fits(in->a, 32, false)) {
    E2("cmp", aWof(ir_base_srcA(in->a, aX(16))), aI(0));    // cmp の即値の形も 31 は sp
  } else {
    E2("cmp", ir_base_srcA(in->a, aX(16)), aI(0));
  }
  int k = ir_select_cset(in);
  if (k) {
    // 1・0（-1・0）を選ぶだけなら cset（csetm）。逆の並びは条件を逆に（2026-11-27）
    E2(k == 1 || k == -1 ? "cset" : "csetm", ir_dstA(in), aCond(k > 0 ? cond : cc_inverse[cond]));
    ir_finish_dstA(in);
    return;
  }
  AOp t = ir_srcA(in->b, aX(16));
  AOp f = ir_srcA(in->c, aX(17));
  E4("csel", ir_dstA(in), t, f, aCond(cond));
  ir_finish_dstA(in);
}

static void ir_emit_tlsaddr(IrInst *in) {
  // codegen.c の gen_tls_addr と同じ計算を、スレッドポインタ（a）から
  AOp tp = ir_srcA(in->a, aX(16));
  AOp d = ir_dstA(in);
  const char *sym = gen_symbol(in->sym);
  if (in->sym->is_definition) {
    E4("add", d, tp, aSym(sym, AS_TPHI), aShift("lsl", 12));
    E3("add", d, d, aSym(sym, AS_TPLO));
  } else {
    Printftn("adrp x17, :gottprel:\"%s\"", sym);
    Printftn("ldr x17, [x17, :gottprel_lo12:\"%s\"]", sym);
    E3("add", d, tp, aX(17));
  }
  ir_finish_dstA(in);
}

// 関数の呼び出し
static void ir_emit_call(IrInst *in) {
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
  // 関数のポインタが x0〜x7 にあれば、引数を写す前に x17 へ
  bool fn_x17 = false;
  if (!in->sym && in->a->reg && ir_is_low_reg(in->a->reg)) {
    E2("mov", aX(17), aX(ir_phys(in->a->reg)));
    fn_x17 = true;
  }
  int pdst[16];
  IrInst *psrc[16];
  bool pimm[16];
  int np = 0;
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
    AOp v = ir_fsrcA(a, 30);
    E2("fmov", aF(in->argregs[i], a->fsz), v);
  }
  ir_par_move(np, pdst, psrc, pimm);
  if (in->ty && is_mem_rtn(in->ty))
    ir_add_imm(aX(8), aX(29), in->rtn_slot); // 大きな構造体の戻り値の領域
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
    ir_add_imm(aX(16), aX(29), in->rtn_slot);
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
static void ir_emit_alloca(IrInst *in) {
  // codegen.c の builtin_alloca と同じ（2026-11-21）。sp を下げ、ガードページを飛び越えないよう上から 4KB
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

static void ir_emit_memzero(IrInst *in) {
  AOp dst = ir_base_srcA(in->a, aX(16));
  if (in->imm > 256) {
    gen_mem_zero(ao_name(dst), in->imm); // 使うのは土台と x17 だけ（大きいものは文字列の行のまま）
    return;
  }
  // codegen.c の gen_mem_zero と同じ命令を、型付きの記録で（2026-11-16）
  for (int64_t i = 0; i < in->imm;) {
    int64_t rem = in->imm - i;
    int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    E2(st_ins(p2), aR(p2 == 8 ? 'x' : 'w', 31), aMem0(dst, i));
    i += p2;
  }
}

static void ir_emit_cas(IrInst *in) {
  // codegen.c の gen_cas と同じ。x3 = アドレス、x2 = 期待する値のアドレス、x0 = 新しい値、x1 = 期待する値、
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

static void ir_emit_xchg(IrInst *in) {
  // codegen.c の gen_exch と同じ。x3 = アドレス、x0 = 書く値、x4 = 前の値、w5 = stlxr の結果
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

static void ir_emit_memcpy(IrInst *in) {
  // gen_mem_copy は x16・x17 を使うので、逃がした値は x6・x7 に読み込む（x0〜x7 は割り当てない。
  // コピーそのものは文字列の行のまま）
  AOp dst = ir_base_srcA(in->a, aX(7));
  AOp src = ir_base_srcA(in->b, aX(6));
  if (in->imm > 256) {
    gen_mem_copy(ao_name(src), ao_name(dst), in->imm);
    return;
  }
  // codegen.c の gen_mem_copy と同じ命令を、型付きの記録で（2026-11-16）
  for (int64_t i = 0; i < in->imm;) {
    int64_t rem = in->imm - i;
    int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    AOp r = aR(p2 == 8 ? 'x' : 'w', 16);
    E2(ld_ins(p2, true), r, aMem0(src, i));
    E2(st_ins(p2), r, aMem0(dst, i));
    i += p2;
  }
}

// インラインアセンブリ
static void ir_emit_asm(IrInst *in) {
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

static void ir_emit_asmout(IrInst *in) {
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
static void ir_emit_param_struct(IrInst *in) {
  ArgInfo ai = gen_classify(in->ty);
  ir_add_imm(aX(16), aX(29), in->rtn_slot);
  if (ai.cls == AC_HFA) {
    for (int i = 0; i < ai.nreg; i++)
      E2("str", aF((int)in->imm + i, ai.elem_sz), aMem(aX(16), i * ai.elem_sz));
  } else {
    for (int i = 0; i < ai.nreg; i++)
      store_gp_exact(xreg[in->imm + i], "x16", i * 8, MIN(8, in->ty->size - i * 8));
  }
}

// 戻り値を x0・v0 などに置いて、出口へ飛ぶ
static void ir_emit_ret(IrInst *in) {
  if (in->nargs) {
    // 語に分けた構造体（x0・x1。値が x0〜x7 にもあるので、並列に写す）
    int pdst[8];
    bool pimm[8] = {0};
    for (int k = 0; k < in->nargs; k++)
      pdst[k] = k;
    ir_par_move(in->nargs, pdst, in->args, pimm);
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
    E2("fmov", aF(0, in->a->fsz), v);
  } else if (in->a) {
    AOp v = ir_srcA(in->a, aX(16));
    if (!ao_same(v, aX(0)))
      E2("mov", aX(0), v);
  }
  {
    char lb[STRBUF_SZ];
    snprintf(lb, STRBUF_SZ, ".L.ir.%" PRIi64 ".rtn", ir_label_base);
    E1("b", aText(lb));
  }
}

static void ir_emit_swtab(IrInst *in, IrBlock *bb) {
  // 表引きの switch（2026-11-27）: 表は行き先のラベルと表の頭の差（4 バイト）。adr・ldrsw・add・br
  char tb[STRBUF_SZ], lb[STRBUF_SZ];
  snprintf(tb, STRBUF_SZ, ".L.swt.%" PRIi64, count());
  AOp ix = ir_srcA(in->a, aX(17));
  E2("adr", aX(16), aText(tb));
  E2("ldrsw", aX(17), aMemIdx(aX(16), ix, 2));
  E3("add", aX(16), aX(16), aX(17));
  E1("br", aX(16));
  Printfsn("%s:", tb);
  for (int i = 0; i < in->nswtab; i++) {
    ir_label(lb, ir_thread(bb->succ[in->swtab[i]]));
    Printftn(".word %s - %s", lb, tb);
  }
}

// 条件分岐
static void ir_emit_cbr(IrInst *in, IrBlock *bb, IrBlock *next_bb) {
  // 行き先が分岐だけのブロック（SSA を抜けるときに分けた辺など）なら、その先へ直接飛ぶ（次のブロック
  // でも、落ちるとそこでもう 1 回飛ぶので、先へ直接飛ぶ。ループの戻りの分岐が 1 つになる）
  IrBlock *t = ir_thread(bb->succ[0]);
  IrBlock *f = ir_thread(bb->succ[1]);
  // cc_name と同じ並び（浮動小数点の比較の mi・pl なども）
  static const char *const bcc[CC_NUM] = {"b.eq", "b.ne", "b.lt", "b.le", "b.gt", "b.ge", "b.lo", "b.ls",
                                    "b.hi", "b.hs", "b.mi", "b.ls", "b.gt", "b.ge", "b.pl"};
  if (ir_fused[in->a->id] && (in->a->op == IR_CALL || in->a->op == IR_AND || in->a->op == IR_SHR ||
                              in->a->op == IR_SAR)) {
    // tbz・tbnz（大きな関数では、出力の前に ir_relax_tbz が届く形に直す）
    AOp r;
    int k;
    if (in->a->op == IR_CALL) {
      r = aR('w', 0);
      k = 0;
    } else {
      k = ir_tbz_bit(in->a);
      r = ir_srcA(in->a->a, aX(16));
      if (k < 32)
        r = aWof(r);
    }
    ir_ntbz++;
    if (t == next_bb) {
      E3("tbz", r, aI(k), ir_labelA(f));
    } else {
      E3("tbnz", r, aI(k), ir_labelA(t));
      if (f != next_bb)
        E1("b", ir_labelA(f));
    }
    return;
  }
  if (ir_fused[in->a->id]) {
    int c = in->a->cond;
    if (t == next_bb) {
      E1(bcc[cc_inverse[c]], ir_labelA(f));
    } else {
      E1(bcc[c], ir_labelA(t));
      if (f != next_bb)
        E1("b", ir_labelA(f));
    }
    return;
  }
  AOp a = ir_srcA(in->a, aX(16));
  if (ir_fits(in->a, 32, true) || ir_fits(in->a, 32, false))
    a = aWof(a);
  if (t == next_bb) {
    E2("cbz", a, ir_labelA(f));
  } else {
    E2("cbnz", a, ir_labelA(t));
    if (f != next_bb)
      E1("b", ir_labelA(f));
  }
}

void ir_emit_inst1(IrInst *in, IrBlock *bb, IrBlock *next_bb) {
  switch (in->op) {
  case IR_PHI:
    return; // phi は前任のコピー
  case IR_PARAM:
    ir_emit_param(in);
    return;
  case IR_CONST:
  case IR_UNDEF:
  case IR_FCONST:
    ir_emit_const(in);
    return;
  case IR_COPY:
    ir_emit_copy(in);
    return;
  case IR_FMADD:
  case IR_FMSUB:
  case IR_FNMSUB: {
    // 入力をすべて読んでから結果を書く（1 命令）
    AOp n = ir_fsrcA(in->a, 30), m = ir_fsrcA(in->b, 31), acc = ir_fsrcA(in->c, 29);
    const char *name = in->op == IR_FMADD ? "fmadd" : in->op == IR_FMSUB ? "fmsub" : "fnmsub";
    E4(name, ir_fdstA(in), n, m, acc);
    ir_finish_fdstA(in);
    return;
  }
  case IR_FADD:
  case IR_FSUB:
  case IR_FMUL:
  case IR_FDIV: {
    static const char *const fnames[] = {[IR_FADD] = "fadd", [IR_FSUB] = "fsub",
                                         [IR_FMUL] = "fmul", [IR_FDIV] = "fdiv"};
    AOp a = ir_fsrcA(in->a, 30);
    AOp b = ir_fsrcA(in->b, 31);
    E3(fnames[in->op], ir_fdstA(in), a, b);
    ir_finish_fdstA(in);
    return;
  }
  case IR_FNEG:
  case IR_FABS:
  case IR_F2F: {
    AOp a = ir_fsrcA(in->a, 30);
    E2(in->op == IR_FNEG ? "fneg" : in->op == IR_FABS ? "fabs" : "fcvt", ir_fdstA(in), a);
    ir_finish_fdstA(in);
    return;
  }
  case IR_FSQRT:
    ir_emit_fsqrt(in);
    return;
  case IR_FCMP:
    ir_emit_fcmp(in);
    return;
  case IR_I2F: {
    AOp d = ir_fdstA(in);
    E2(in->sign ? "scvtf" : "ucvtf", d, ir_srcA(in->a, aX(16)));
    ir_finish_fdstA(in);
    return;
  }
  case IR_F2I: {
    AOp d = ir_dstA(in);
    E2(in->sign ? "fcvtzs" : "fcvtzu", d, ir_fsrcA(in->a, 30));
    ir_finish_dstA(in);
    return;
  }
  case IR_ADD:
  case IR_SUB:
  case IR_MUL:
  case IR_SDIV:
  case IR_UDIV:
  case IR_AND:
  case IR_OR:
  case IR_XOR:
  case IR_SHL:
  case IR_SHR:
  case IR_SAR:
    ir_emit_binary(in);
    return;
  case IR_SREM:
  case IR_UREM:
    ir_emit_rem(in);
    return;
  case IR_BSWAP:
    ir_emit_bswap(in);
    return;
  case IR_NEG:
  case IR_NOT: {
    AOp d = ir_dstA(in), a = ir_srcA(in->a, aX(16));
    if (in->wform) {
      d = aWof(d);
      a = aWof(a);
    }
    E2(in->op == IR_NEG ? "neg" : "mvn", d, a);
    ir_finish_dstA(in);
    return;
  }
  case IR_EXT:
    ir_emit_ext(in);
    return;
  case IR_BOOL:
    if (ir_fits(in->a, 32, true) || ir_fits(in->a, 32, false))
      E2("cmp", aWof(ir_base_srcA(in->a, aX(16))), aI(0));    // cmp の即値の形も 31 は sp
    else
      E2("cmp", ir_base_srcA(in->a, aX(16)), aI(0));
    E2("cset", ir_dstA(in), aCond(CC_NE));
    ir_finish_dstA(in);
    return;
  case IR_CMP:
    ir_emit_cmp(in);
    return;
  case IR_SELECT:
    ir_emit_select(in);
    return;
  case IR_LADDR:
    ir_add_imm(ir_dstA(in), aX(29), in->imm);
    ir_finish_dstA(in);
    return;
  case IR_GADDR:
    ir_e_symaddr(ir_dstA(in), in->sym);
    ir_finish_dstA(in);
    return;
  case IR_TP:
    E2("mrs", ir_dstA(in), aText("tpidr_el0"));
    ir_finish_dstA(in);
    return;
  case IR_TLSADDR:
    ir_emit_tlsaddr(in);
    return;
  case IR_LOAD:
    ir_emit_load(in);
    return;
  case IR_STORE:
    ir_emit_store(in);
    return;
  case IR_CALL:
    ir_emit_call(in);
    return;
  case IR_X1:
    if (!in->prev || in->prev->op != IR_CALL)
      internal_error();   // 呼び出しのすぐ後に置く（ir_funcall）
    if (!in->reg && !in->spill)
      return;
    E2("mov", ir_dstA(in), aX(1));
    ir_finish_dstA(in);
    return;
  case IR_ALLOCA:
    ir_emit_alloca(in);
    return;
  case IR_UNREACH:
    return;
  case IR_MEMZERO:
    ir_emit_memzero(in);
    return;
  case IR_CAS:
    ir_emit_cas(in);
    return;
  case IR_XCHG:
    ir_emit_xchg(in);
    return;
  case IR_MEMCPY:
    ir_emit_memcpy(in);
    return;
  case IR_ASM:
    ir_emit_asm(in);
    return;
  case IR_ASMOUT:
    ir_emit_asmout(in);
    return;
  case IR_PARAM_STRUCT:
    ir_emit_param_struct(in);
    return;
  case IR_RET:
    ir_emit_ret(in);
    return;
  case IR_BR:
    if (bb->succ[0] != next_bb && ir_thread(bb->succ[0]) != next_bb)
      E1("b", ir_labelA(ir_thread(bb->succ[0])));
    return;
  case IR_INDBR:
    E1("br", ir_base_srcA(in->a, aX(16)));
    return;
  case IR_SWTAB:
    ir_emit_swtab(in, bb);
    return;
  case IR_LABELADDR:
    Printftn("adr %s, .L.jmp.%" PRIi64, ao_name(ir_dstA(in)), in->imm);
    ir_finish_dstA(in);
    return;
  case IR_CBR:
    ir_emit_cbr(in, bb, next_bb);
    return;
  }
  internal_error();
}
