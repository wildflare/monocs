// 中間表現: 命令ごとの出力（AArch64）

#include "../ir_int.h"

// ロード・ストアの番地。土台は x16、アドレス計算の作業用は x8
static AOp ir_mem_operand(IrInst *in) {
  if (in->page)
    return aMemLo12(ir_srcA(in->a, aX(16)), gen_symbol(in->a->sym), in->a->imm);
  AOp base = in->fp_base ? aX(29) : ir_base_srcA(in->a, aX(16));
  if (in->c && in->w32)
    return aMemIdxSx(base, ir_srcA(in->c, aX(8)), in->shift);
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
    if (in->reg && !ao_same(ir_fdstA(in), r))
      E2("fmov", ir_fdstA(in), r);
    else if (!in->reg)
      E2("str", r, ir_fmem(in->spill, in->fsz, aX(16)));
    return;
  }
  if (in->reg) {
    if (ir_phys(in->reg) != in->imm)
      E2("mov", aX(ir_phys(in->reg)), aX((int)in->imm));
  } else
    E2("str", aX((int)in->imm), ir_fmem(in->spill, 8, aX(16)));
}

// fmov d, #imm に書ける数（±(16〜31) / 16 × 2^(-3〜4)）なら、その文字列を buf に
static bool ir_fmov_imm(char *buf, uint64_t bits, int fsz) {
  int m = fsz == 8 ? 52 : 23, bias = fsz == 8 ? 1023 : 127;
  int e = (int)(bits >> m & (uint64_t)(2 * bias + 1)) - bias;
  if (fsz == VEC_FSZ || (bits & ((1ULL << (m - 4)) - 1)) || e < -3 || e > 4)
    return false;
  int n = (16 + (int)(bits >> (m - 4) & 15)) << (e + 3);      // 128 倍した値
  snprintf(buf, STRBUF_SZ, "#%s%d.%07d", bits >> (fsz * 8 - 1) & 1 ? "-" : "", n / 128, n % 128 * 78125);
  return true;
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
      // 1.0・0.5・-2.0 など、命令の中に書ける数（8 ビットの即値）は fmov 1 つで（2026-12-28）
      char imm[STRBUF_SZ];
      if (ir_fmov_imm(imm, bits, in->fsz)) {
        E2("fmov", ir_fdstA(in), aText(imm));
        ir_finish_fdstA(in);
        return;
      }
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
  if (ir_emits_nothing(in))
    return; // 使われない、同じ所にある
  // 逃がした値・定数は、写す先のレジスタに直接読む（2026-12-29。前は x17 に読んでから mov していた）
  if (dst->fp) {
    AOp s = ir_fsrcA(in->a, dst->reg ? dst->reg - 32 : 31);
    if (dst->reg) {
      AOp d = aF(dst->reg - 32, dst->fsz);
      if (!ao_same(d, s)) {
        if (dst->fsz == VEC_FSZ)
          E2("mov", ir_varr(d, ".16b"), ir_varr(s, ".16b"));
        else
          E2("fmov", d, s);
      }
    } else {
      E2("str", s, ir_fmem(dst->spill, dst->fsz, aX(16)));
    }
    return;
  }
  AOp s = ir_srcA(in->a, aX(dst->reg ? ir_phys(dst->reg) : 17));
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

static void ir_emit_tlsaddr(IrInst *in) {
  // gen_addr.c の gen_tls_addr と同じ計算を、スレッドポインタ（a）から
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

// copy なら、表は元のものを使い、分岐だけを出す（ir_dispatch.c）
void ir_emit_swtab(IrInst *in, IrBlock *bb, bool copy) {
  // 表引きの switch（2026-11-27）: 表は行き先のラベルと表の頭の差（4 バイト）。adr・ldrsw・add・br
  char tb[STRBUF_SZ], lb[STRBUF_SZ];
  if (!in->imm)
    in->imm = count();
  snprintf(tb, STRBUF_SZ, ".L.swt.%" PRIi64, in->imm);
  AOp ix = ir_srcA(in->a, aX(17));
  E2("adr", aX(16), aText(tb));
  E2("ldrsw", aX(17), aMemIdx(aX(16), ix, 2));
  E3("add", aX(16), aX(16), aX(17));
  E1("br", aX(16));
  if (copy)
    return;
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
  if (in->w32)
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
  case IR_FRND: {
    static const char *const rnd[] = {[FR_TRUNC] = "frintz", [FR_CEIL] = "frintp", [FR_FLOOR] = "frintm", [FR_ROUND] = "frinta",
                                      [FR_RINT] = "frintx", [FR_NEARBY] = "frinti", [FR_EVEN] = "frintn"};
    AOp a = ir_fsrcA(in->a, 30);
    E2(rnd[in->imm], ir_fdstA(in), a);
    ir_finish_fdstA(in);
    return;
  }
  case IR_FSQRT:
    ir_emit_fsqrt(in);
    return;
  case IR_FCMP:
    ir_emit_fcmp(in);
    return;
  case IR_VLD:
  case IR_VGET:
    ir_emit_vld(in);
    return;
  case IR_VST:
    ir_emit_vst(in);
    return;
  case IR_VEC:
    ir_emit_vec(in);
    return;
  case IR_I2F: {
    AOp d = ir_fdstA(in);
    if (in->imm)
      E3(in->sign ? "scvtf" : "ucvtf", d, ir_srcA(in->a, aX(16)), aI(in->imm));
    else
      E2(in->sign ? "scvtf" : "ucvtf", d, ir_srcA(in->a, aX(16)));
    ir_finish_fdstA(in);
    return;
  }
  case IR_F2B: {
    AOp d = ir_dstA(in), a = ir_fsrcA(in->a, 30);
    E2("fmov", in->size == 4 ? aWof(d) : d, a);
    ir_finish_dstA(in);
    return;
  }
  case IR_B2F: {
    AOp d = ir_fdstA(in), a = ir_srcA(in->a, aX(16));
    E2("fmov", d, in->fsz == 4 ? aWof(a) : a);
    ir_finish_fdstA(in);
    return;
  }
  case IR_F2I: {
    AOp d = ir_dstA(in);
    AOp r = in->size == 4 ? aWof(d) : d;      // w なら、上位は 0（使う側は下位 32 ビットだけか、広げてから使う）
    static const char *const to_int[][2] = {[FR_TRUNC] = {"fcvtzu", "fcvtzs"}, [FR_CEIL] = {"fcvtpu", "fcvtps"},
                                            [FR_FLOOR] = {"fcvtmu", "fcvtms"}, [FR_ROUND] = {"fcvtau", "fcvtas"}};
    if (in->imm)
      E3(to_int[in->cond][in->sign], r, ir_fsrcA(in->a, 30), aI(in->imm));
    else
      E2(to_int[in->cond][in->sign], r, ir_fsrcA(in->a, 30));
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
  case IR_MULH: {
    AOp a = ir_srcA(in->a, aX(16)), b = ir_srcA(in->b, aX(17));
    E3(in->sign ? "smulh" : "umulh", ir_dstA(in), a, b);
    ir_finish_dstA(in);
    return;
  }
  case IR_ROR: {
    AOp a = ir_srcA(in->a, aX(16)), d = ir_dstA(in);
    E3("ror", in->wform ? aWof(d) : d, in->wform ? aWof(a) : a, aI(in->b->imm));
    ir_finish_dstA(in);
    return;
  }
  case IR_MADD:
  case IR_MSUB:
    ir_emit_muladd(in);
    return;
  case IR_RBIT:
  case IR_CLZ: {
    AOp d = ir_dstA(in), a = ir_srcA(in->a, aX(16));
    E2(in->op == IR_RBIT ? "rbit" : "clz", in->size == 8 ? d : aWof(d), in->size == 8 ? a : aWof(a));
    ir_finish_dstA(in);
    return;
  }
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
    if (in->w32)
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
    ir_add_imm(ir_dstA(in), aX(29), ir_fofs(in->imm));
    ir_finish_dstA(in);
    return;
  case IR_GADDR:
    if (in->page) {
      if (in->reg)      // なければ、使う所で作る（ir_srcA）
        ir_e_page(ir_dstA(in), in);
      return;
    }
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
    if (!in->prev || (in->prev->op != IR_CALL && in->prev->op != IR_X1))
      internal_error();   // 呼び出しのすぐ後に置く（ir_funcall）
    if (!in->reg && !in->spill)
      return;
    if (in->fp) {
      E2("fmov", ir_fdstA(in), aF((int)in->imm, in->fsz));
      ir_finish_fdstA(in);
      return;
    }
    if (!ao_same(ir_dstA(in), aX(1)))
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
    if (bb->succ[0] != next_bb && ir_thread(bb->succ[0]) != next_bb) {
      IrBlock *to = ir_thread(bb->succ[0]);
      IrInst *first = to->first;
      while (first != to->last && ir_emits_nothing(first))
        first = first->next;
      if (first->op == IR_INDBR)    // goto *p に飛ぶだけなら、その場で br（2026-12-29。行き先の予想も、命令ごとに分かれて当たりやすい）
        E1("br", ir_base_srcA(first->a, aX(16)));
      else if (!ir_emit_dispatch(to))
        E1("b", ir_labelA(to));
    }
    return;
  case IR_INDBR:
    E1("br", ir_base_srcA(in->a, aX(16)));
    return;
  case IR_SWTAB:
    ir_emit_swtab(in, bb, false);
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
