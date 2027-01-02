// 中間表現: 整数の計算・比較・選ぶ命令の出力（AArch64）

#include "../ir_int.h"

// 整数の二項演算（余りを除く）
void ir_emit_binary(IrInst *in) {
  static const char *const names[] = {
    [IR_ADD] = "add", [IR_SUB] = "sub", [IR_MUL] = "mul", [IR_SDIV] = "sdiv",
    [IR_UDIV] = "udiv", [IR_AND] = "and", [IR_OR] = "orr", [IR_XOR] = "eor",
    [IR_SHL] = "lsl", [IR_SHR] = "lsr", [IR_SAR] = "asr",
  };
  bool flags = (in->op == IR_ADD || in->op == IR_SUB) && in->flags;
  if (ir_fused[in->id])
    return;   // x & 2^k を分岐（tbz・tbnz）とまとめた（IR_CBR が出す）
  // add・sub の即値の形では、番号 31 は xzr ではなく sp（定数 0 の入力は mov で x16 に。2026-11-21、QuickJS）
  bool imm_b = ir_imm_operand(in, in->b);  // 定数がレジスタを持っていても即値で（2026-11-21）
  AOp a = imm_b && (in->op == IR_ADD || in->op == IR_SUB) ? ir_base_srcA(in->a, aX(16)) : ir_srcA(in->a, aX(16));
  AOp d = ir_dstA(in);
  bool w = in->wform || ir_nsw_w(in) || (in->op == IR_SAR && in->low32 && in->w32) || (in->op == IR_UDIV && in->wide);
  if (w) {
    a = aWof(a);
    d = aWof(d);
  } else if (in->op == IR_MUL && in->wide) {
    E3(in->wide == 1 ? "umull" : "smull", d, aWof(a), aWof(ir_srcA(in->b, aX(17))));
    ir_finish_dstA(in);
    return;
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
    E3(in->op == IR_ADD ? flags ? "subs" : "sub" : flags ? "adds" : "add", d, a, aI(-in->b->imm));
  } else if (imm_b) {
    bool logic = in->op == IR_AND || in->op == IR_OR || in->op == IR_XOR;
    E3(flags ? in->op == IR_ADD ? "adds" : "subs" : names[in->op], d, a, aI(logic && w ? (int64_t)(uint32_t)in->b->imm : in->b->imm));
  } else if (in->bnot && !in->fp && in->op != IR_MUL) {
    AOp b = ir_srcA(in->b, aX(17));
    E3(in->op == IR_AND ? "bic" : in->op == IR_OR ? "orn" : "eon", d, a, w ? aWof(b) : b);
  } else if (in->bshift) {
    static const char *const sh[] = {"ror", "lsl", "lsr", "asr"};
    if (w && (in->bshift & 63) >= 32)
      internal_error();   // ir_fold_shifted は w の形には 32 未満だけ
    AOp b = ir_srcA(in->b, aX(17));
    E4(flags ? in->op == IR_ADD ? "adds" : "subs" : names[in->op], d, a, w ? aWof(b) : b, aShift(sh[in->bshift >> 6], in->bshift & 63));
  } else {
    AOp b = ir_srcA(in->b, aX(17));
    E3(flags ? in->op == IR_ADD ? "adds" : "subs" : names[in->op], d, a, w ? aWof(b) : b);
  }
  if (w && in->nsw && !in->low32)
    E2("sxtw", ir_dstA(in), d);
  ir_finish_dstA(in);
}

// 余り（割って、掛けて、引く）
void ir_emit_rem(IrInst *in) {
  AOp a = ir_srcA(in->a, aX(16));
  AOp b = ir_srcA(in->b, aX(17));
  if (ir_nsw_w(in)) {
    AOp d = ir_dstA(in);
    E3("sdiv", aR('w', 8), aWof(a), aWof(b));
    E4("msub", aWof(d), aR('w', 8), aWof(b), aWof(a));
    if (!in->low32)
      E2("sxtw", d, aWof(d));
  } else if (in->op == IR_UREM && in->wide) {
    E3("udiv", aR('w', 8), aWof(a), aWof(b));
    E4("msub", aWof(ir_dstA(in)), aR('w', 8), aWof(b), aWof(a));
  } else {
    E3(in->op == IR_SREM ? "sdiv" : "udiv", aX(8), a, b);
    E4("msub", ir_dstA(in), aX(8), b, a);
  }
  ir_finish_dstA(in);
}

// 積和（c + a*b、c - a*b）
void ir_emit_muladd(IrInst *in) {
  AOp a = ir_srcA(in->a, aX(16)), b = ir_srcA(in->b, aX(17)), c = ir_srcA(in->c, aX(8)), d = ir_dstA(in);
  const char *name = in->op == IR_MADD ? "madd" : "msub";
  if (in->size == 4)
    E4(name, aWof(d), aWof(a), aWof(b), aWof(c));
  else if (in->wide)
    E4(in->op == IR_MADD ? (in->wide == 1 ? "umaddl" : "smaddl") : in->wide == 1 ? "umsubl" : "smsubl", d,
       aWof(a), aWof(b), c);
  else
    E4(name, d, a, b, c);
  if (in->size == 4 && in->nsw && !in->low32)
    E2("sxtw", d, aWof(d));
  ir_finish_dstA(in);
}

void ir_emit_bswap(IrInst *in) {
  AOp d = ir_dstA(in), a = ir_srcA(in->a, aX(16));
  if (in->size == 8)
    E2("rev", d, a);
  else
    E2(in->size == 4 ? "rev" : "rev16", aWof(d), aWof(a));   // 上位は 0（size 2 の入力は上位が 0）
  ir_finish_dstA(in);
}

// size バイトへの拡張
void ir_emit_ext(IrInst *in) {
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
void ir_emit_cmp(IrInst *in) {
  if (in->flags) {
    if (!ir_fused[in->id])
      internal_error();
    return;
  }
  bool imm_b = ir_imm_operand(in, in->b);  // 定数がレジスタを持っていても即値で（2026-11-21）
  AOp a = imm_b ? ir_base_srcA(in->a, aX(16)) : ir_srcA(in->a, aX(16));    // 即値の形では 31 は sp
  bool w = in->w32;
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

void ir_emit_select(IrInst *in) {
  // a が 0 でなければ b、0 なら c（2026-11-26）。a が直前の比較ならその条件のまま（ir_mark_fused）、
  // ほかは a を 0 と比べる（IR_CBR の cbnz と同じく、32 ビットに収まる値は w で）
  int cond = CC_NE;
  if (ir_fused[in->a->id]) {
    cond = in->a->cond;
  } else if (in->w32) {
    E2("cmp", aWof(ir_base_srcA(in->a, aX(16))), aI(0));    // cmp の即値の形も 31 は sp
  } else {
    E2("cmp", ir_base_srcA(in->a, aX(16)), aI(0));
  }
  if (in->fp) {       // 逃がした値を読んでも、フラグは変わらない
    AOp t = ir_fsrcA(in->b, 30), f = ir_fsrcA(in->c, 31);
    E4("fcsel", ir_fdstA(in), t, f, aCond(cond));
    ir_finish_fdstA(in);
    return;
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
  if (in->bshift) {     // ir_fold_select: c に 1 を足す・反転する・符号を変える。4 が立っていれば、a が真のときに c のほう
    static const char *const names[] = {"csel", "csinc", "csinv", "csneg"};
    if (in->bshift & 4)
      cond = cc_inverse[cond];
    AOp d = ir_dstA(in);
    E4(names[in->bshift & 3], in->wform ? aWof(d) : d, in->wform ? aWof(t) : t, in->wform ? aWof(f) : f, aCond(cond));
    ir_finish_dstA(in);
    return;
  }
  E4("csel", ir_dstA(in), t, f, aCond(cond));
  ir_finish_dstA(in);
}
